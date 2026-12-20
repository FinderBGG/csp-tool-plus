#include "ScrollbarHideMath.h"
#include "TestAssert.h"
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using namespace ScrollbarHideMath;

static void TestNormalizationAndKeys() {
    CSPPLUS_REQUIRE(NormalizePaletteTitle(L"  图层  ") == L"图层");
    CSPPLUS_REQUIRE(NormalizePaletteTitle(L"工具\t\t属性\r\n") == L"工具 属性");
    CSPPLUS_REQUIRE(NormalizePaletteTitle(L"素材[所有素材]") == L"素材[所有素材]");
    CSPPLUS_REQUIRE(NormalizePaletteTitle(L"   \x01\x02  ") == L"");

    CSPPLUS_REQUIRE(MakePaletteKey(L"图层", 0x1234) == L"图层");
    CSPPLUS_REQUIRE(MakePaletteKey(L"素材[所有素材]", 0x1234) == L"素材[所有素材]");
    CSPPLUS_REQUIRE(MakePaletteKey(L"   ", 0x00ab12cd) == L"cmd:00AB12CD");
    CSPPLUS_REQUIRE(MakePaletteKey(L"", 0, 0x4597438) == L"view:4597438");
    CSPPLUS_REQUIRE(MakePaletteKey(L"", 0, 0) == L"");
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
        CSPPLUS_REQUIRE(esc.find(L'|') == std::wstring::npos);
        { const bool _csp_ok = static_cast<bool>(esc.find(L'=') == std::wstring::npos); CSPPLUS_REQUIRE_MSG(_csp_ok, "esc.find(L'=') == std::wstring::npos"); }
        CSPPLUS_REQUIRE(esc.find(L'[') == std::wstring::npos);
        CSPPLUS_REQUIRE(esc.find(L']') == std::wstring::npos);
        CSPPLUS_REQUIRE(esc.find(L';') == std::wstring::npos);
        CSPPLUS_REQUIRE(UnescapeKeyToken(esc) == NormalizePaletteTitle(s));
    }

    HiddenPaletteStore store;
    for (const auto& s : samples) {
        CSPPLUS_REQUIRE(!store.IsHidden(s));
        { const bool _csp_ok = static_cast<bool>(store.Toggle(s) == true); CSPPLUS_REQUIRE_MSG(_csp_ok, "store.Toggle(s) == true"); }
        CSPPLUS_REQUIRE(store.IsHidden(s));
    }
    CSPPLUS_REQUIRE(store.Count() == samples.size());
    const auto serialized = store.Serialize();
    CSPPLUS_REQUIRE(!serialized.empty());

    HiddenPaletteStore restored;
    restored.LoadSerialized(serialized);
    CSPPLUS_REQUIRE(restored.Count() == samples.size());
    for (const auto& s : samples) {
        CSPPLUS_REQUIRE(restored.IsHidden(s));
    }

    // Toggling an existing palette removes it cleanly; empty key is ignored.
    { const bool _csp_ok = static_cast<bool>(restored.Toggle(L"图层") == false); CSPPLUS_REQUIRE_MSG(_csp_ok, "restored.Toggle(L\"图层\") == false"); }
    CSPPLUS_REQUIRE(!restored.IsHidden(L"图层"));
    { const bool _csp_ok = static_cast<bool>(restored.Toggle(L"") == false); CSPPLUS_REQUIRE_MSG(_csp_ok, "restored.Toggle(L\"\") == false"); }
    CSPPLUS_REQUIRE(restored.Count() == samples.size() - 1);

    // Malformed / trailing / empty pipe segments are ignored gracefully.
    HiddenPaletteStore noisy;
    noisy.LoadSerialized(L"||图层|%ZZ|工具属性|");
    CSPPLUS_REQUIRE(noisy.IsHidden(L"图层"));
    CSPPLUS_REQUIRE(noisy.IsHidden(L"工具属性"));
    CSPPLUS_REQUIRE(noisy.IsHidden(L"%ZZ"));
    CSPPLUS_REQUIRE(noisy.Count() == 3);
    puts("PASS ScrollbarHide escaping, INI serialization round-trip and malformed input handling");
}

static void TestMasterSwitchGating() {
    // Master switch in 视觉优化 gates both menu injection and scrollbar hiding,
    // while preserving the per-palette set when toggled off and back on.
    CSPPLUS_REQUIRE(!ShouldInjectPaletteMenu(false));
    CSPPLUS_REQUIRE(ShouldInjectPaletteMenu(true));
    CSPPLUS_REQUIRE(!ShouldHidePaletteScrollbar(false, false));
    CSPPLUS_REQUIRE(!ShouldHidePaletteScrollbar(false, true));
    CSPPLUS_REQUIRE(!ShouldHidePaletteScrollbar(true, false));
    CSPPLUS_REQUIRE(ShouldHidePaletteScrollbar(true, true));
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
        CSPPLUS_REQUIRE(after == expected[idx]);
        CSPPLUS_REQUIRE(store.IsHidden(pool[idx]) == expected[idx]);

        if ((step % 50) == 0) {
            const auto ser = store.Serialize();
            HiddenPaletteStore copy;
            copy.LoadSerialized(ser);
            CSPPLUS_REQUIRE(copy.Count() == store.Count());
            for (size_t i = 0; i < pool.size(); ++i) {
                CSPPLUS_REQUIRE(copy.IsHidden(pool[i]) == expected[i]);
            }
        }
    }
    puts("PASS ScrollbarHide 5000-step randomized toggle & serialization fuzz");
}

static void TestReducedMinWidthMath() {
    // Normal resizable palette (modeX = 2, 3, 4, 5) subtracts hidden vertical scrollbar width.
    CSPPLUS_REQUIRE(ComputeReducedMinWidth(200, 10000, 2, 12) == 188);
    CSPPLUS_REQUIRE(ComputeReducedMinWidth(180, 10000, 3, 14) == 166);
    CSPPLUS_REQUIRE(ComputeReducedMinWidth(160, 10000, 4, 28) == 132);
    // Floor clamp prevents collapsing below safe minimum width.
    CSPPLUS_REQUIRE(ComputeReducedMinWidth(55, 10000, 2, 14) == kMinPaletteWidthFloor);
    CSPPLUS_REQUIRE(ComputeReducedMinWidth(40, 10000, 2, 14) == 40);
    // Fixed-width palettes (modeX == 1 or minW == maxW) stay completely untouched.
    CSPPLUS_REQUIRE(ComputeReducedMinWidth(180, 180, 1, 14) == 180);
    CSPPLUS_REQUIRE(ComputeReducedMinWidth(180, 180, 2, 14) == 180);
    // Non-scrollable palettes (hiddenBarW <= 0) stay completely untouched.
    CSPPLUS_REQUIRE(ComputeReducedMinWidth(200, 10000, 2, 0) == 200);
    CSPPLUS_REQUIRE(ComputeReducedMinWidth(200, 10000, 2, -12) == 200);

    // Scrollbar width selector across PWScrollView, UXScrollView, both, and neither.
    CSPPLUS_REQUIRE(SelectHiddenVerticalBarWidth(false, 12, false, 14) == 0);
    CSPPLUS_REQUIRE(SelectHiddenVerticalBarWidth(true, 12, false, 14) == 12);
    CSPPLUS_REQUIRE(SelectHiddenVerticalBarWidth(false, 12, true, 14) == 14);
    CSPPLUS_REQUIRE(SelectHiddenVerticalBarWidth(true, 12, true, 21) == 21);
    CSPPLUS_REQUIRE(SelectHiddenVerticalBarWidth(true, 24, true, 14) == 24);
    CSPPLUS_REQUIRE(SelectHiddenVerticalBarWidth(true, 999, false, 0) == 0); // bogus sanity clamp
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
