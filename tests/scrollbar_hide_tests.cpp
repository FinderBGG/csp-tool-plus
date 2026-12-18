#include "ScrollbarHideMath.h"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using namespace ScrollbarHideMath;

static void TestNormalizationAndKeys() {
    assert(NormalizePaletteTitle(L"  图层  ") == L"图层");
    assert(NormalizePaletteTitle(L"工具\t\t属性\r\n") == L"工具 属性");
    assert(NormalizePaletteTitle(L"素材[所有素材]") == L"素材[所有素材]");
    assert(NormalizePaletteTitle(L"   \x01\x02  ") == L"");

    assert(MakePaletteKey(L"图层", 0x1234) == L"图层");
    assert(MakePaletteKey(L"素材[所有素材]", 0x1234) == L"素材[所有素材]");
    assert(MakePaletteKey(L"   ", 0x00ab12cd) == L"cmd:00AB12CD");
    assert(MakePaletteKey(L"", 0, 0x4597438) == L"view:4597438");
    assert(MakePaletteKey(L"", 0, 0) == L"");
    puts("PASS ScrollbarHide key normalization and fallbacks");
}

static void TestEscapingAndSerializationRoundTrip() {
    const std::vector<std::wstring> samples = {
        L"图层",
        L"子工具",
        L"工具属性",
        L"笔刷尺寸",
        L"素材[所有素材]",
        L"素材[3D|人物=测试;100%]",
        L"\"引号\"与'单引号'",
        L"History",
        L"Auto Action",
    };

    for (const auto& s : samples) {
        const auto esc = EscapeKeyToken(s);
        assert(esc.find(L'|') == std::wstring::npos);
        assert(esc.find(L'=') == std::wstring::npos);
        assert(esc.find(L'[') == std::wstring::npos);
        assert(esc.find(L']') == std::wstring::npos);
        assert(esc.find(L';') == std::wstring::npos);
        assert(UnescapeKeyToken(esc) == NormalizePaletteTitle(s));
    }

    HiddenPaletteStore store;
    for (const auto& s : samples) {
        assert(!store.IsHidden(s));
        assert(store.Toggle(s) == true);
        assert(store.IsHidden(s));
    }
    assert(store.Count() == samples.size());
    const auto serialized = store.Serialize();
    assert(!serialized.empty());

    HiddenPaletteStore restored;
    restored.LoadSerialized(serialized);
    assert(restored.Count() == samples.size());
    for (const auto& s : samples) {
        assert(restored.IsHidden(s));
    }

    // Toggling an existing palette removes it cleanly; empty key is ignored.
    assert(restored.Toggle(L"图层") == false);
    assert(!restored.IsHidden(L"图层"));
    assert(restored.Toggle(L"") == false);
    assert(restored.Count() == samples.size() - 1);

    // Malformed / trailing / empty pipe segments are ignored gracefully.
    HiddenPaletteStore noisy;
    noisy.LoadSerialized(L"||图层|%ZZ|工具属性|");
    assert(noisy.IsHidden(L"图层"));
    assert(noisy.IsHidden(L"工具属性"));
    assert(noisy.IsHidden(L"%ZZ"));
    assert(noisy.Count() == 3);
    puts("PASS ScrollbarHide escaping, INI serialization round-trip and malformed input handling");
}

static void TestMasterSwitchGating() {
    // Master switch in 视觉优化 gates both menu injection and scrollbar hiding,
    // while preserving the per-palette set when toggled off and back on.
    assert(!ShouldInjectPaletteMenu(false));
    assert(ShouldInjectPaletteMenu(true));
    assert(!ShouldHidePaletteScrollbar(false, false));
    assert(!ShouldHidePaletteScrollbar(false, true));
    assert(!ShouldHidePaletteScrollbar(true, false));
    assert(ShouldHidePaletteScrollbar(true, true));
    puts("PASS ScrollbarHide master switch gating");
}

static void TestFuzzToggleAndSerialize() {
    uint64_t rng = 0x517cc1b727220a95ULL;
    auto next = [&]() -> uint32_t {
        rng ^= rng << 13;
        rng ^= rng >> 7;
        rng ^= rng << 17;
        return static_cast<uint32_t>(rng);
    };
    const std::vector<std::wstring> pool = {
        L"图层", L"图层属性", L"子工具", L"工具属性", L"笔刷尺寸",
        L"素材[所有素材]", L"素材[图像|纹理]", L"历史记录", L"自动动作",
        L"颜色组", L"导航器", L"时间轴", L"快速访问", L"cmd:00010203",
    };
    std::vector<bool> expected(pool.size(), false);
    HiddenPaletteStore store;

    for (int step = 0; step < 5000; ++step) {
        const size_t idx = next() % pool.size();
        const bool after = store.Toggle(pool[idx]);
        expected[idx] = !expected[idx];
        assert(after == expected[idx]);
        assert(store.IsHidden(pool[idx]) == expected[idx]);

        if ((step % 50) == 0) {
            const auto ser = store.Serialize();
            HiddenPaletteStore copy;
            copy.LoadSerialized(ser);
            assert(copy.Count() == store.Count());
            for (size_t i = 0; i < pool.size(); ++i) {
                assert(copy.IsHidden(pool[i]) == expected[i]);
            }
        }
    }
    puts("PASS ScrollbarHide 5000-step randomized toggle & serialization fuzz");
}

static void TestReducedMinWidthMath() {
    // Normal resizable palette (modeX = 2, 3, 4, 5) subtracts hidden vertical scrollbar width.
    assert(ComputeReducedMinWidth(200, 10000, 2, 12) == 188);
    assert(ComputeReducedMinWidth(180, 10000, 3, 14) == 166);
    assert(ComputeReducedMinWidth(160, 10000, 4, 28) == 132);
    // Floor clamp prevents collapsing below safe minimum width.
    assert(ComputeReducedMinWidth(55, 10000, 2, 14) == kMinPaletteWidthFloor);
    assert(ComputeReducedMinWidth(40, 10000, 2, 14) == 40);
    // Fixed-width palettes (modeX == 1 or minW == maxW) stay completely untouched.
    assert(ComputeReducedMinWidth(180, 180, 1, 14) == 180);
    assert(ComputeReducedMinWidth(180, 180, 2, 14) == 180);
    // Non-scrollable palettes (hiddenBarW <= 0) stay completely untouched.
    assert(ComputeReducedMinWidth(200, 10000, 2, 0) == 200);
    assert(ComputeReducedMinWidth(200, 10000, 2, -12) == 200);

    // Scrollbar width selector across PWScrollView, UXScrollView, both, and neither.
    assert(SelectHiddenVerticalBarWidth(false, 12, false, 14) == 0);
    assert(SelectHiddenVerticalBarWidth(true, 12, false, 14) == 12);
    assert(SelectHiddenVerticalBarWidth(false, 12, true, 14) == 14);
    assert(SelectHiddenVerticalBarWidth(true, 12, true, 21) == 21);
    assert(SelectHiddenVerticalBarWidth(true, 24, true, 14) == 24);
    assert(SelectHiddenVerticalBarWidth(true, 999, false, 0) == 0); // bogus sanity clamp
    puts("PASS ScrollbarHide reduced min-width and vertical bar width selection");
}

int main() {
    TestNormalizationAndKeys();
    TestEscapingAndSerializationRoundTrip();
    TestMasterSwitchGating();
    TestReducedMinWidthMath();
    TestFuzzToggleAndSerialize();
    puts("ALL scrollbar_hide_tests PASSED.");
    return 0;
}
