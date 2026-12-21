#include "TestAssert.h"
#include "LayerLabelStyle.h"
#include <cstdio>
#include <cstdlib>

static int failed = 0;
static int passed = 0;
#define CHECK(cond) do { \
    ::CspPlusTestAssert::RegisterSummaryOnce(); \
    ::CspPlusTestAssert::ExecutedCounter().fetch_add(1u, std::memory_order_relaxed); \
    if (!(cond)) { \
        ::CspPlusTestAssert::FailedCounter().fetch_add(1u, std::memory_order_relaxed); \
        std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond); \
        ++failed; \
    } else { \
        ++passed; \
    } \
} while (0)

int main() {
    using namespace LayerLabel;

    // 1. Default style matches user specification: disabled by default, omit flags UNCHECKED by default.
    {
        auto s = DefaultStyle();
        CHECK(!s.enabled);
        CHECK(!s.hideOpacity100);
        CHECK(!s.hideNormalBlend);
        CHECK(s.separator == Separator::Space);
        CHECK(s.row1.size() == 1 && s.row1[0] == Field::Name);
        CHECK(s.row2.size() == 2 && s.row2[0] == Field::Opacity && s.row2[1] == Field::BlendMode);
        CHECK(s.IsVisible(Field::Name) && s.IsVisible(Field::Opacity) && s.IsVisible(Field::BlendMode));
    }

    // 2. Formatting default two-line mode: normal 100% still shows 100% and 正常 because omit defaults are false.
    {
        auto s = DefaultStyle(true);
        RowInput r{};
        r.name = L"线稿";
        r.hasOpacity = true;
        r.opacityPercent = 100;
        r.hasBlendMode = true;
        r.blendModeId = 0;
        r.blendModeName = L"正常";
        auto out = FormatRow(s, r, true);
        CHECK(out.line1 == L"线稿");
        CHECK(out.line2 == L"100% 正常");
        CHECK(out.line1ContainsName && !out.line2ContainsName);
    }

    // 3. Omit flags enabled: 100% and 正常 hidden -> collapses cleanly to single line.
    {
        auto s = DefaultStyle(true);
        s.hideOpacity100 = true;
        s.hideNormalBlend = true;
        RowInput r{};
        r.name = L"线稿";
        r.opacityPercent = 100;
        r.blendModeId = 0;
        r.blendModeName = L"正常";
        auto out = FormatRow(s, r, true);
        CHECK(out.line1 == L"线稿");
        CHECK(out.line2.empty());
        CHECK(!out.isTwoLine());

        // Non-default layer still shows both.
        r.opacityPercent = 65;
        r.blendModeId = 2;
        r.blendModeName = L"正片叠底";
        auto out2 = FormatRow(s, r, true);
        CHECK(out2.line1 == L"线稿");
        CHECK(out2.line2 == L"65% 正片叠底");
    }

    // 4. Custom single-line arrangement: [混合模式] · [不透明度] · [图层名] on Row 1, Row 2 empty.
    {
        auto s = DefaultStyle(true);
        CHECK(s.MoveUp(Field::BlendMode));
        CHECK(s.MoveUp(Field::Opacity));
        // Now row1 = [Name, BlendMode, Opacity], row2 = []
        CHECK(s.MoveField(Field::BlendMode, 0, 0));
        CHECK(s.MoveField(Field::Opacity, 0, 1));
        CHECK(s.row1.size() == 3 && s.row1[0] == Field::BlendMode && s.row1[1] == Field::Opacity && s.row1[2] == Field::Name);
        CHECK(s.row2.empty());
        s.separator = Separator::Dot;

        RowInput r{};
        r.name = L"二分阴影";
        r.opacityPercent = 65;
        r.blendModeId = 2;
        r.blendModeName = L"正片叠底";
        auto out = FormatRow(s, r, true);
        CHECK(out.line1 == L"正片叠底 \u00B7 65% \u00B7 二分阴影");
        CHECK(out.line2.empty());
    }

    // 5. Compact single-line row fallback when twoLineAvailable == false.
    {
        auto s = DefaultStyle(true);
        s.separator = Separator::Slash;
        RowInput r{};
        r.name = L"阴影";
        r.opacityPercent = 50;
        r.blendModeId = 2;
        r.blendModeName = L"正片叠底";
        auto out = FormatRow(s, r, false);
        CHECK(out.line1 == L"阴影 / 50% / 正片叠底");
        CHECK(out.line2.empty());
    }

    // 6. Paper / non-opacity / non-blend layer skips unavailable fields gracefully.
    {
        auto s = DefaultStyle(true);
        RowInput r{};
        r.name = L"纸张";
        r.hasOpacity = false;
        r.hasBlendMode = false;
        auto out = FormatRow(s, r, true);
        CHECK(out.line1 == L"纸张");
        CHECK(out.line2.empty());
    }

    // 7. Visibility guard: cannot hide the very last visible field.
    {
        auto s = DefaultStyle(true);
        CHECK(s.ToggleVisible(Field::Opacity));
        CHECK(s.ToggleVisible(Field::BlendMode));
        CHECK(!s.ToggleVisible(Field::Name)); // last visible must stay on
        CHECK(s.VisibleCount() == 1 && s.IsVisible(Field::Name));
    }

    // 8. MoveLeft / MoveRight / MoveUp / MoveDown edge cases.
    {
        auto s = DefaultStyle(true);
        CHECK(!s.MoveLeft(Field::Name));
        CHECK(!s.MoveRight(Field::Name));
        CHECK(!s.MoveUp(Field::Name));
        CHECK(s.MoveDown(Field::Name));
        CHECK(s.row1.empty() && s.row2.size() == 3);
        CHECK(s.MoveLeft(Field::Name));
        CHECK(s.row2[1] == Field::Name);
        CHECK(s.MoveRight(Field::Name));
        CHECK(s.row2[2] == Field::Name);
    }

    // 9. INI encoding/decoding & malformed input normalization.
    {
        auto s = DefaultStyle(true);
        s.row1 = {Field::Opacity, Field::Name};
        s.row2 = {Field::BlendMode};
        s.visible = {true, false, true};
        const auto r1s = EncodeFieldList(s.row1);
        const auto r2s = EncodeFieldList(s.row2);
        const auto vs = EncodeVisibleMask(s.visible);
        CHECK(r1s == L"opacity,name");
        CHECK(r2s == L"blend");
        CHECK(vs == L"name,blend");

        Style loaded;
        loaded.row1 = DecodeFieldList(r1s);
        loaded.row2 = DecodeFieldList(r2s);
        loaded.visible = DecodeVisibleMask(vs);
        loaded.Normalize();
        CHECK(loaded.row1 == s.row1 && loaded.row2 == s.row2 && loaded.visible == s.visible);

        // Malformed duplicates / missing tokens normalize cleanly to all 3 unique fields.
        Style broken;
        broken.row1 = DecodeFieldList(L"name,name,bogus");
        broken.row2 = DecodeFieldList(L"name");
        broken.visible = {false, false, false};
        broken.separator = static_cast<Separator>(99);
        broken.Normalize();
        CHECK(broken.row1.size() + broken.row2.size() == 3);
        CHECK(broken.VisibleCount() >= 1);
        CHECK(broken.separator == Separator::Space);
    }

    // 10. Opacity raw 0..256 conversion matches CSP rounding.
    {
        CHECK(OpacityRawToPercent(0) == 0);
        CHECK(OpacityRawToPercent(128) == 50);
        CHECK(OpacityRawToPercent(256) == 100);
        CHECK(OpacityRawToPercent(255) == 100);
        CHECK(OpacityRawToPercent(26) == 10);
        CHECK(OpacityRawToPercent(-5) == 0);
        CHECK(OpacityRawToPercent(300) == 100);
    }

    // 11. Never-blank fallback if all displayed tokens are omitted on a layer.
    {
        auto s = DefaultStyle(true);
        s.visible = {false, true, false};
        s.hideOpacity100 = true;
        RowInput r{};
        r.name = L"底色";
        r.opacityPercent = 100;
        auto out = FormatRow(s, r, true);
        CHECK(out.line1 == L"底色");
    }

    // 12. Blend warning tint preserved when blend mode is sole item on a line.
    {
        auto s = DefaultStyle(true);
        s.row1 = {Field::Name, Field::Opacity};
        s.row2 = {Field::BlendMode};
        RowInput r{};
        r.name = L"文件夹 1";
        r.opacityPercent = 100;
        r.blendModeId = 0x1e;
        r.blendModeFlag = 2;
        r.blendModeName = L"穿透";
        auto out = FormatRow(s, r, true);
        CHECK(out.line1 == L"文件夹 1 100%");
        CHECK(out.line2 == L"穿透");
        CHECK(!out.line1BlendWarning && out.line2BlendWarning);
    }

    // 12b. Bilingual field & separator labels (ZhCN / EnUS).
    {
        CspPlus::UiLanguage::SetMode(CspPlus::UiLanguage::Mode::ZhCN);
        CHECK(std::wstring(FieldDisplayName(Field::Name)) == L"图层名");
        CHECK(std::wstring(FieldDisplayName(Field::Opacity)) == L"不透明度");
        CHECK(std::wstring(FieldDisplayName(Field::BlendMode)) == L"混合模式");
        CHECK(std::wstring(SeparatorLabel(Separator::Space)) == L"空格");
        CspPlus::UiLanguage::SetMode(CspPlus::UiLanguage::Mode::EnUS);
        CHECK(std::wstring(FieldDisplayName(Field::Name)) == L"Layer Name");
        CHECK(std::wstring(FieldDisplayName(Field::Opacity)) == L"Opacity");
        CHECK(std::wstring(FieldDisplayName(Field::BlendMode)) == L"Blend Mode");
        CHECK(std::wstring(SeparatorLabel(Separator::Space)) == L"Space");
        CspPlus::UiLanguage::ResetForTests();
    }

    // 13. Regression: CSP 5.1.5 places [item+0x70] visually ABOVE [item+0x60].
    //     Verify topLine is always upper, bottomLine is always lower, and singleLine
    //     union is ALWAYS non-empty (fixing swapped rows + blank single-line / both-omit bug).
    {
        // Native CSP 5.1.5 two-line geometry: subRect70 on top (y=4..20, icons trimmed right=180),
        // nameRect60 on bottom (y=20..36, full right=220).
        const RectI nameRect60{50, 20, 220, 36};
        const RectI subRect70{50, 4, 180, 20};
        const auto boxes = ResolveTextBoxes(nameRect60, subRect70, true);
        CHECK(boxes.hasTwoLines);
        CHECK(boxes.topLine.top == 4 && boxes.topLine.bottom == 20 && boxes.topLine.right == 180);
        CHECK(boxes.bottomLine.top == 20 && boxes.bottomLine.bottom == 36 && boxes.bottomLine.right == 220);
        CHECK(boxes.topLine.top < boxes.bottomLine.top);
        CHECK(boxes.singleLine.IsNonEmpty());
        CHECK(boxes.singleLine.left == 50 && boxes.singleLine.right == 180);
        CHECK(boxes.singleLine.top == 4 && boxes.singleLine.bottom == 36);

        // Alternate layout where nameRect60 sits above subRect70 still orders top/bottom cleanly.
        const auto boxesAlt = ResolveTextBoxes(RectI{50, 4, 220, 20}, RectI{50, 20, 180, 36}, true);
        CHECK(boxesAlt.topLine.top == 4 && boxesAlt.bottomLine.top == 20);
        CHECK(boxesAlt.singleLine.IsNonEmpty());
        CHECK(boxesAlt.singleLine.top == 4 && boxesAlt.singleLine.bottom == 36 && boxesAlt.singleLine.right == 180);

        // Single-line CSP row (small/no thumbnail, subRect70 empty).
        const auto boxesSingle = ResolveTextBoxes(RectI{40, 2, 200, 20}, RectI{0, 0, 0, 0}, false);
        CHECK(!boxesSingle.hasTwoLines);
        CHECK(boxesSingle.singleLine.IsNonEmpty());
        CHECK(boxesSingle.singleLine.top == 2 && boxesSingle.singleLine.bottom == 20);

        // Super-narrow panel where right-side status icons collapse subRect70 width to <= 0:
        // singleLine must fall back to bottomLine so text never disappears.
        const auto boxesNarrow = ResolveTextBoxes(RectI{50, 20, 120, 36}, RectI{50, 4, 48, 20}, true);
        CHECK(boxesNarrow.hasTwoLines);
        CHECK(boxesNarrow.singleLine.IsNonEmpty());
        CHECK(boxesNarrow.singleLine.top == 20 && boxesNarrow.singleLine.bottom == 36 && boxesNarrow.singleLine.right == 120);
    }

    // 14. Regression: Row 1 empty (all tokens on Row 2), Row 2 empty (all tokens on Row 1),
    //     and both omit checkboxes enabled all collapse cleanly to non-empty single-line text + rect.
    {
        const auto boxes = ResolveTextBoxes(RectI{50, 20, 220, 36}, RectI{50, 4, 180, 20}, true);
        RowInput r{};
        r.name = L"图层 1";
        r.opacityPercent = 100;
        r.blendModeId = 0;
        r.blendModeName = L"正常";

        // All tokens on Row 2 (Row 1 empty)
        auto sRow1Empty = DefaultStyle(true);
        sRow1Empty.row1.clear();
        sRow1Empty.row2 = {Field::Name, Field::Opacity, Field::BlendMode};
        auto out1 = FormatRow(sRow1Empty, r, boxes.hasTwoLines);
        CHECK(!out1.isTwoLine() && out1.line1 == L"图层 1 100% 正常" && boxes.singleLine.IsNonEmpty());

        // All tokens on Row 1 (Row 2 empty)
        auto sRow2Empty = DefaultStyle(true);
        sRow2Empty.row1 = {Field::BlendMode, Field::Opacity, Field::Name};
        sRow2Empty.row2.clear();
        auto out2 = FormatRow(sRow2Empty, r, boxes.hasTwoLines);
        CHECK(!out2.isTwoLine() && out2.line1 == L"正常 100% 图层 1" && boxes.singleLine.IsNonEmpty());

        // Default dual-row with BOTH omit checkboxes enabled on a Normal/100% layer
        auto sBothOmit = DefaultStyle(true);
        sBothOmit.hideOpacity100 = true;
        sBothOmit.hideNormalBlend = true;
        auto out3 = FormatRow(sBothOmit, r, boxes.hasTwoLines);
        CHECK(!out3.isTwoLine() && out3.line1 == L"图层 1" && boxes.singleLine.IsNonEmpty());
    }

    // 15. Three-row support: MoveDown/MoveUp across Row 1/2/3, 3-line FormatRow,
    //     sparse compaction, Row-3-only single-line collapse, and compact 1-line join.
    {
        auto s = DefaultStyle(true);
        CHECK(s.row3.empty());
        // Move BlendMode from Row 2 -> Row 3
        CHECK(s.MoveDown(Field::BlendMode));
        CHECK(!s.MoveDown(Field::BlendMode)); // already in Row 3 (max row)
        CHECK(s.row1.size() == 1 && s.row1[0] == Field::Name);
        CHECK(s.row2.size() == 1 && s.row2[0] == Field::Opacity);
        CHECK(s.row3.size() == 1 && s.row3[0] == Field::BlendMode);

        RowInput r{};
        r.name = L"高光";
        r.opacityPercent = 45;
        r.blendModeId = 12;
        r.blendModeFlag = 2;
        r.blendModeName = L"发光减淡";

        auto out3 = FormatRow(s, r, true);
        CHECK(out3.LineCount() == 3 && out3.isThreeLine() && !out3.isTwoLine());
        CHECK(out3.line1 == L"高光" && out3.line1ContainsName);
        CHECK(out3.line2 == L"45%" && !out3.line2ContainsName);
        CHECK(out3.line3 == L"发光减淡" && out3.line3BlendWarning);

        // Compact 1-line thumbnail mode joins all 3 rows with separator.
        s.separator = Separator::Pipe;
        auto outCompact = FormatRow(s, r, false);
        CHECK(outCompact.LineCount() == 1 && outCompact.line1 == L"高光 | 45% | 发光减淡");

        // Sparse 3-row: Row 2 hidden/omitted -> Row 1 + Row 3 compact cleanly to 2 lines.
        s.hideOpacity100 = true;
        r.opacityPercent = 100;
        auto outSparse = FormatRow(s, r, true);
        CHECK(outSparse.LineCount() == 2 && outSparse.isTwoLine());
        CHECK(outSparse.line1 == L"高光" && outSparse.line2 == L"发光减淡");

        // All tokens on Row 3 (Row 1 and Row 2 empty) -> single line, never blank.
        auto sRow3Only = DefaultStyle(true);
        sRow3Only.row1.clear();
        sRow3Only.row2.clear();
        sRow3Only.row3 = {Field::BlendMode, Field::Opacity, Field::Name};
        r.opacityPercent = 80;
        auto outRow3Only = FormatRow(sRow3Only, r, true);
        CHECK(outRow3Only.LineCount() == 1 && outRow3Only.line1 == L"发光减淡 80% 高光");

        // MoveUp from Row 3 -> Row 2 -> Row 1
        CHECK(s.MoveUp(Field::BlendMode));
        int rw = -1; size_t idx = 0;
        CHECK(s.FindField(Field::BlendMode, rw, idx) && rw == 1);
        CHECK(s.MoveUp(Field::BlendMode));
        CHECK(s.FindField(Field::BlendMode, rw, idx) && rw == 0);
        CHECK(!s.MoveUp(Field::BlendMode));

        // Normalize preserves unique fields across all 3 rows & SameConfig detects Row3 diff.
        Style a = DefaultStyle(true);
        Style b = a;
        CHECK(a.SameConfig(b));
        b.MoveDown(Field::BlendMode);
        CHECK(!a.SameConfig(b));
        b.Normalize();
        CHECK(b.row1.size() + b.row2.size() + b.row3.size() == 3 && b.row3.size() == 1);
    }

    // 16. Three-line ResolveTextBoxes across Medium, Large, and Extra Large thumbnail rows.
    {
        // Medium row (36px tall): subRect70=2..18 (icons trimmed right=180), nameRect60=18..34 (right=220)
        const auto med = ResolveTextBoxes(RectI{50, 18, 220, 34}, RectI{50, 2, 180, 18}, true, RectI{0, 0, 230, 36});
        CHECK(med.threeLines[0].IsNonEmpty() && med.threeLines[1].IsNonEmpty() && med.threeLines[2].IsNonEmpty());
        CHECK(med.threeLines[0].top < med.threeLines[1].top && med.threeLines[1].top < med.threeLines[2].top);
        CHECK(med.threeLines[0].top >= 1 && med.threeLines[2].bottom <= 35);
        CHECK(med.threeLines[0].right == 180 && med.threeLines[2].right == 220);

        // Large row (52px tall): expands cleanly to 48px (16px per line), centered vertically.
        const auto lg = ResolveTextBoxes(RectI{50, 26, 220, 42}, RectI{50, 10, 180, 26}, true, RectI{0, 0, 230, 52});
        CHECK(lg.threeLines[2].bottom - lg.threeLines[0].top == 48);
        CHECK(lg.threeLines[0].top >= 1 && lg.threeLines[2].bottom <= 51);

        // Extra Large row (80px tall): capped to 1.5x native 2-line height (48px) and centered, not overstretched.
        const auto xl = ResolveTextBoxes(RectI{50, 40, 220, 56}, RectI{50, 24, 180, 40}, true, RectI{0, 0, 230, 80});
        CHECK(xl.threeLines[2].bottom - xl.threeLines[0].top == 48);
        CHECK(xl.threeLines[0].top >= 10 && xl.threeLines[2].bottom <= 70);
    }

    std::printf("LayerLabelStyle tests: %d passed, %d failed\n", passed, failed);
    return failed ? 1 : 0;
}
