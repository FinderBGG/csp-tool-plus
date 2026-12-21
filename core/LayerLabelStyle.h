#pragma once
#include "UiLanguage.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace LayerLabel {

enum class Field : uint8_t {
    Name = 0,
    Opacity = 1,
    BlendMode = 2,
    Count = 3
};

enum class Separator : uint8_t {
    Space = 0, // " "
    Dot = 1,   // " · "
    Slash = 2, // " / "
    Pipe = 3,  // " | "
    Colon = 4, // " : "
    Count = 5
};

inline constexpr size_t kFieldCount = static_cast<size_t>(Field::Count);
inline constexpr size_t kSeparatorCount = static_cast<size_t>(Separator::Count);
inline constexpr int kMaxRows = 3;

inline const wchar_t* FieldDisplayName(Field f) noexcept {
    using CspPlus::UiLanguage::Pick;
    switch (f) {
    case Field::Name: return Pick(L"图层名", L"Layer Name");
    case Field::Opacity: return Pick(L"不透明度", L"Opacity");
    case Field::BlendMode: return Pick(L"混合模式", L"Blend Mode");
    default: return L"";
    }
}

inline const wchar_t* FieldTokenName(Field f) noexcept {
    switch (f) {
    case Field::Name: return L"name";
    case Field::Opacity: return L"opacity";
    case Field::BlendMode: return L"blend";
    default: return L"";
    }
}

inline bool ParseFieldToken(std::wstring_view token, Field& out) noexcept {
    if (token == L"name") { out = Field::Name; return true; }
    if (token == L"opacity") { out = Field::Opacity; return true; }
    if (token == L"blend") { out = Field::BlendMode; return true; }
    return false;
}

inline const wchar_t* SeparatorText(Separator sep) noexcept {
    switch (sep) {
    case Separator::Space: return L" ";
    case Separator::Dot: return L" \u00B7 ";
    case Separator::Slash: return L" / ";
    case Separator::Pipe: return L" | ";
    case Separator::Colon: return L" : ";
    default: return L" ";
    }
}

inline const wchar_t* SeparatorLabel(Separator sep) noexcept {
    using CspPlus::UiLanguage::Pick;
    switch (sep) {
    case Separator::Space: return Pick(L"空格", L"Space");
    case Separator::Dot: return Pick(L"中点 (·)", L"Dot (·)");
    case Separator::Slash: return Pick(L"斜杠 (/)", L"Slash (/)");
    case Separator::Pipe: return Pick(L"竖线 (|)", L"Pipe (|)");
    case Separator::Colon: return Pick(L"冒号 (:)", L"Colon (:)");
    default: return Pick(L"空格", L"Space");
    }
}

struct Style {
    bool enabled = false;
    std::vector<Field> row1{Field::Name};
    std::vector<Field> row2{Field::Opacity, Field::BlendMode};
    std::vector<Field> row3{};
    std::array<bool, kFieldCount> visible{true, true, true};
    Separator separator = Separator::Space;
    bool hideOpacity100 = false;
    bool hideNormalBlend = false;
    uint32_t generation = 1;

    bool SameConfig(const Style& other) const noexcept {
        return enabled == other.enabled &&
               row1 == other.row1 &&
               row2 == other.row2 &&
               row3 == other.row3 &&
               visible == other.visible &&
               separator == other.separator &&
               hideOpacity100 == other.hideOpacity100 &&
               hideNormalBlend == other.hideNormalBlend;
    }

    std::vector<Field>& RowVec(int row) noexcept {
        if (row == 0) return row1;
        if (row == 1) return row2;
        return row3;
    }

    const std::vector<Field>& RowVec(int row) const noexcept {
        if (row == 0) return row1;
        if (row == 1) return row2;
        return row3;
    }

    bool IsVisible(Field f) const noexcept {
        const auto idx = static_cast<size_t>(f);
        return idx < kFieldCount && visible[idx];
    }

    int VisibleCount() const noexcept {
        int n = 0;
        for (bool v : visible) if (v) ++n;
        return n;
    }

    bool FindField(Field f, int& rowOut, size_t& indexOut) const noexcept {
        for (int r = 0; r < kMaxRows; ++r) {
            const auto& vec = RowVec(r);
            for (size_t i = 0; i < vec.size(); ++i) {
                if (vec[i] == f) { rowOut = r; indexOut = i; return true; }
            }
        }
        return false;
    }

    void Normalize() {
        std::array<bool, kFieldCount> seen{};
        auto filter = [&](std::vector<Field>& row) {
            std::vector<Field> clean;
            clean.reserve(kFieldCount);
            for (Field f : row) {
                const auto idx = static_cast<size_t>(f);
                if (idx < kFieldCount && !seen[idx]) {
                    seen[idx] = true;
                    clean.push_back(f);
                }
            }
            row = std::move(clean);
        };
        filter(row1);
        filter(row2);
        filter(row3);
        // Append any missing canonical fields to their default rows.
        if (!seen[static_cast<size_t>(Field::Name)]) row1.push_back(Field::Name);
        if (!seen[static_cast<size_t>(Field::Opacity)]) row2.push_back(Field::Opacity);
        if (!seen[static_cast<size_t>(Field::BlendMode)]) row2.push_back(Field::BlendMode);

        if (VisibleCount() == 0) visible[static_cast<size_t>(Field::Name)] = true;
        if (static_cast<uint8_t>(separator) >= kSeparatorCount) separator = Separator::Space;
    }

    bool ToggleVisible(Field f) noexcept {
        const auto idx = static_cast<size_t>(f);
        if (idx >= kFieldCount) return false;
        if (visible[idx] && VisibleCount() <= 1) return false;
        visible[idx] = !visible[idx];
        return true;
    }

    bool MoveField(Field f, int targetRow, size_t targetIndex) {
        if (targetRow < 0 || targetRow >= kMaxRows) return false;
        int curRow = -1;
        size_t curIdx = 0;
        if (!FindField(f, curRow, curIdx)) return false;

        auto& src = RowVec(curRow);
        auto& dst = RowVec(targetRow);
        if (curRow == targetRow) {
            if (targetIndex >= src.size()) targetIndex = src.size() - 1;
            if (targetIndex == curIdx) return false;
            src.erase(src.begin() + static_cast<ptrdiff_t>(curIdx));
            src.insert(src.begin() + static_cast<ptrdiff_t>(targetIndex), f);
            return true;
        }
        src.erase(src.begin() + static_cast<ptrdiff_t>(curIdx));
        if (targetIndex > dst.size()) targetIndex = dst.size();
        dst.insert(dst.begin() + static_cast<ptrdiff_t>(targetIndex), f);
        return true;
    }

    bool MoveLeft(Field f) {
        int row = -1; size_t idx = 0;
        if (!FindField(f, row, idx) || idx == 0) return false;
        return MoveField(f, row, idx - 1);
    }

    bool MoveRight(Field f) {
        int row = -1; size_t idx = 0;
        if (!FindField(f, row, idx)) return false;
        const auto& vec = RowVec(row);
        if (idx + 1 >= vec.size()) return false;
        return MoveField(f, row, idx + 1);
    }

    bool MoveUp(Field f) {
        int row = -1; size_t idx = 0;
        if (!FindField(f, row, idx) || row <= 0) return false;
        return MoveField(f, row - 1, RowVec(row - 1).size());
    }

    bool MoveDown(Field f) {
        int row = -1; size_t idx = 0;
        if (!FindField(f, row, idx) || row >= kMaxRows - 1) return false;
        return MoveField(f, row + 1, RowVec(row + 1).size());
    }
};

inline Style DefaultStyle(bool enabled = false) {
    Style s;
    s.enabled = enabled;
    s.row1 = {Field::Name};
    s.row2 = {Field::Opacity, Field::BlendMode};
    s.row3 = {};
    s.visible = {true, true, true};
    s.separator = Separator::Space;
    s.hideOpacity100 = false;
    s.hideNormalBlend = false;
    return s;
}

inline std::wstring EncodeFieldList(const std::vector<Field>& fields) {
    std::wstring out;
    for (size_t i = 0; i < fields.size(); ++i) {
        if (i) out.push_back(L',');
        out += FieldTokenName(fields[i]);
    }
    return out;
}

inline std::vector<Field> DecodeFieldList(std::wstring_view raw) {
    std::vector<Field> out;
    size_t pos = 0;
    while (pos <= raw.size()) {
        size_t comma = raw.find(L',', pos);
        if (comma == std::wstring_view::npos) comma = raw.size();
        auto part = raw.substr(pos, comma - pos);
        while (!part.empty() && (part.front() == L' ' || part.front() == L'\t')) part.remove_prefix(1);
        while (!part.empty() && (part.back() == L' ' || part.back() == L'\t')) part.remove_suffix(1);
        Field f{};
        if (ParseFieldToken(part, f)) out.push_back(f);
        if (comma == raw.size()) break;
        pos = comma + 1;
    }
    return out;
}

inline std::wstring EncodeVisibleMask(const std::array<bool, kFieldCount>& visible) {
    std::vector<Field> list;
    for (size_t i = 0; i < kFieldCount; ++i) {
        if (visible[i]) list.push_back(static_cast<Field>(i));
    }
    return EncodeFieldList(list);
}

inline std::array<bool, kFieldCount> DecodeVisibleMask(std::wstring_view raw) {
    std::array<bool, kFieldCount> mask{false, false, false};
    const auto fields = DecodeFieldList(raw);
    for (Field f : fields) {
        const auto idx = static_cast<size_t>(f);
        if (idx < kFieldCount) mask[idx] = true;
    }
    if (!mask[0] && !mask[1] && !mask[2]) mask = {true, true, true};
    return mask;
}

struct RowInput {
    std::wstring_view name;
    std::wstring_view extraSuffix;   // e.g. paper/frame suffix after " : "
    std::wstring_view celLabel;      // optional animation cel label
    bool celPrefix = false;
    bool hasOpacity = true;
    int opacityPercent = 100;        // 0..100
    bool hasBlendMode = true;
    int blendModeId = 0;             // 0 = Normal
    int blendModeFlag = 1;           // 1 = normal color, 2 = warning tint (e.g. Through)
    std::wstring_view blendModeName; // localized CSP blend mode text
};

struct FormattedLines {
    std::wstring line1;
    std::wstring line2;
    std::wstring line3;
    bool line1ContainsName = false;
    bool line2ContainsName = false;
    bool line3ContainsName = false;
    bool line1BlendWarning = false;
    bool line2BlendWarning = false;
    bool line3BlendWarning = false;

    int LineCount() const noexcept {
        if (!line3.empty()) return 3;
        if (!line2.empty()) return 2;
        if (!line1.empty()) return 1;
        return 0;
    }
    bool isTwoLine() const noexcept { return !line2.empty() && line3.empty(); }
    bool isThreeLine() const noexcept { return !line3.empty(); }
};

struct RectI {
    int32_t left = 0;
    int32_t top = 0;
    int32_t right = 0;
    int32_t bottom = 0;
    bool IsNonEmpty() const noexcept { return left < right && top < bottom; }
    void Offset(int32_t dx, int32_t dy) noexcept {
        left += dx; right += dx;
        top += dy; bottom += dy;
    }
};

struct ResolvedTextBoxes {
    RectI topLine{};
    RectI bottomLine{};
    RectI singleLine{};
    RectI threeLines[3]{};
    bool hasTwoLines = false;
};

// Resolves CSP's [item+0x60] (name slot), [item+0x70] (sub-info slot), and optional
// [item+0x40] (full row bounds) into visual 1-line, 2-line, and 3-line rects.
// In CSP 5.1.5's multi-line layer list, [item+0x70] sits visually ABOVE [item+0x60]
// (subRect70.top < nameRect60.top), so ordering by Y ensures Row 1 is always on top
// and single-line/three-line layouts never produce inverted (top >= bottom) rects.
inline ResolvedTextBoxes ResolveTextBoxes(
    const RectI& nameRect60,
    const RectI& subRect70,
    bool hasSubRect,
    const RectI& rowBounds40 = RectI{}) noexcept
{
    ResolvedTextBoxes out{};
    out.hasTwoLines = hasSubRect;
    if (!hasSubRect) {
        out.topLine = nameRect60;
        out.singleLine = nameRect60;
        out.threeLines[0] = nameRect60;
        return out;
    }
    if (subRect70.top < nameRect60.top) {
        out.topLine = subRect70;
        out.bottomLine = nameRect60;
    } else {
        out.topLine = nameRect60;
        out.bottomLine = subRect70;
    }
    const int32_t unionLeft = (std::max)(out.topLine.left, out.bottomLine.left);
    const int32_t unionTop = (std::min)(out.topLine.top, out.bottomLine.top);
    const int32_t unionRight = (std::min)(out.topLine.right, out.bottomLine.right);
    const int32_t unionBottom = (std::max)(out.topLine.bottom, out.bottomLine.bottom);

    RectI merged{unionLeft, unionTop, unionRight, unionBottom};
    if (!merged.IsNonEmpty()) {
        merged = out.bottomLine.IsNonEmpty() ? out.bottomLine : out.topLine;
    }
    out.singleLine = merged;

    // 3-line layout: expand gently into the layer row's own vertical padding when
    // available (e.g. Large / Extra Large thumbnails), while capping to 1.5x of the
    // native 2-line span so extra-tall rows keep the 3 lines neatly grouped and centered.
    const int32_t unionH = (std::max)(1, unionBottom - unionTop);
    int32_t blockTop = unionTop;
    int32_t blockBottom = unionBottom;
    if (rowBounds40.IsNonEmpty() &&
        rowBounds40.top <= unionTop &&
        rowBounds40.bottom >= unionBottom) {
        const int32_t rowH = rowBounds40.bottom - rowBounds40.top;
        const int32_t availH = (std::max)(unionH, rowH - 2);
        const int32_t desiredH = (unionH * 3) / 2;
        const int32_t blockH = (std::min)(desiredH, availH);
        const int32_t centerY = (rowBounds40.top + rowBounds40.bottom) / 2;
        blockTop = (std::max)(rowBounds40.top + 1, centerY - blockH / 2);
        blockBottom = (std::min)(rowBounds40.bottom - 1, blockTop + blockH);
        if (blockBottom - blockTop < unionH) {
            blockTop = unionTop;
            blockBottom = unionBottom;
        }
    }
    const int32_t blockH = (std::max)(3, blockBottom - blockTop);
    const int32_t ys[4] = {
        blockTop,
        blockTop + blockH / 3,
        blockTop + (blockH * 2) / 3,
        blockBottom
    };
    const int32_t safeRight = unionRight;
    const int32_t fullRight = (std::max)(out.topLine.right, out.bottomLine.right);
    for (int k = 0; k < 3; ++k) {
        const bool overlapsIconSlot = (ys[k] < subRect70.bottom && ys[k + 1] > subRect70.top);
        int32_t right = overlapsIconSlot ? safeRight : fullRight;
        if (right <= unionLeft && !overlapsIconSlot) right = fullRight;
        out.threeLines[k] = RectI{unionLeft, ys[k], right, ys[k + 1]};
    }
    return out;
}

inline int OpacityRawToPercent(int raw256) noexcept {
    if (raw256 <= 0) return 0;
    if (raw256 >= 256) return 100;
    // Matches CSP's 0xb045f0: round(raw * 100.0 / 256.0)
    return static_cast<int>((static_cast<double>(raw256) * 100.0) / 256.0 + 0.5);
}

inline FormattedLines FormatRow(const Style& style, const RowInput& in, bool multiLineAvailable) {
    FormattedLines result{};
    const std::wstring_view sep = SeparatorText(style.separator);

    auto buildNameText = [&]() -> std::wstring {
        std::wstring s;
        if (!in.celLabel.empty() && !multiLineAvailable) {
            if (in.celPrefix) {
                s.append(in.celLabel);
                s.push_back(L' ');
                s.append(in.name);
            } else {
                s.append(in.name);
                s.append(L" (");
                s.append(in.celLabel);
                s.push_back(L')');
            }
        } else {
            s.append(in.name);
        }
        if (!in.extraSuffix.empty()) {
            s.append(L" : ");
            s.append(in.extraSuffix);
        }
        return s;
    };

    struct BuiltRow {
        std::wstring text;
        bool hasName = false;
        bool blendWarn = false;
    };

    auto formatRowTokens = [&](const std::vector<Field>& fields) -> BuiltRow {
        BuiltRow br{};
        int tokenCount = 0;
        bool hasBlendWarn = false;
        for (Field f : fields) {
            if (!style.IsVisible(f)) continue;
            std::wstring piece;
            if (f == Field::Name) {
                piece = buildNameText();
                if (!piece.empty()) br.hasName = true;
            } else if (f == Field::Opacity) {
                if (in.hasOpacity) {
                    const int pct = std::clamp(in.opacityPercent, 0, 100);
                    if (!(style.hideOpacity100 && pct >= 100)) {
                        piece = std::to_wstring(pct) + L"%";
                    }
                }
            } else if (f == Field::BlendMode) {
                if (in.hasBlendMode && !in.blendModeName.empty()) {
                    if (!(style.hideNormalBlend && in.blendModeId == 0)) {
                        piece.assign(in.blendModeName);
                        if (in.blendModeFlag == 2) hasBlendWarn = true;
                    }
                }
            }
            if (piece.empty()) continue;
            if (!br.text.empty()) br.text.append(sep);
            br.text.append(piece);
            ++tokenCount;
        }
        br.blendWarn = (tokenCount == 1 && hasBlendWarn);
        return br;
    };

    BuiltRow rows[kMaxRows] = {
        formatRowTokens(style.row1),
        formatRowTokens(style.row2),
        formatRowTokens(style.row3)
    };

    // Preserve animation cel label cleanly in multi-line mode when an empty slot is available.
    if (multiLineAvailable && !in.celLabel.empty()) {
        if (rows[1].text.empty()) {
            rows[1].text.assign(in.celLabel);
        } else if (rows[2].text.empty()) {
            rows[2].text.assign(in.celLabel);
        }
    }

    // Compact non-empty rows while preserving top-to-bottom order.
    BuiltRow active[kMaxRows]{};
    int count = 0;
    for (int r = 0; r < kMaxRows; ++r) {
        if (!rows[r].text.empty()) {
            active[count++] = std::move(rows[r]);
        }
    }

    if (count == 1) {
        result.line1 = std::move(active[0].text);
        result.line1ContainsName = active[0].hasName;
        result.line1BlendWarning = active[0].blendWarn;
    } else if (count >= 2) {
        if (multiLineAvailable) {
            result.line1 = std::move(active[0].text);
            result.line1ContainsName = active[0].hasName;
            result.line1BlendWarning = active[0].blendWarn;

            result.line2 = std::move(active[1].text);
            result.line2ContainsName = active[1].hasName;
            result.line2BlendWarning = active[1].blendWarn;

            if (count >= 3) {
                result.line3 = std::move(active[2].text);
                result.line3ContainsName = active[2].hasName;
                result.line3BlendWarning = active[2].blendWarn;
            }
        } else {
            for (int i = 0; i < count; ++i) {
                if (i > 0) result.line1.append(sep);
                result.line1.append(active[i].text);
                result.line1ContainsName = result.line1ContainsName || active[i].hasName;
            }
            result.line1BlendWarning = false;
        }
    }

    // Never leave a layer row completely blank if all fields were omitted by rules.
    if (result.line1.empty() && !in.name.empty()) {
        result.line1 = buildNameText();
        result.line1ContainsName = true;
    }
    return result;
}

} // namespace LayerLabel
