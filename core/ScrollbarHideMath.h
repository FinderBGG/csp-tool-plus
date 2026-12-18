#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <set>
#include <string>
#include <vector>

namespace ScrollbarHideMath {

// Normalizes a raw palette title (e.g. L"图层", L"素材[所有素材]") into a
// deterministic, INI-safe persistent key. Strips control characters and trims
// surrounding whitespace; caps length to keep INI lines bounded.
inline std::wstring NormalizePaletteTitle(const std::wstring& raw) {
    std::wstring out;
    out.reserve(raw.size());
    bool lastSpace = false;
    for (wchar_t c : raw) {
        const bool isSpace = (c == L' ' || c == L'\t' || c == 0x3000);
        if (isSpace) {
            if (!out.empty() && !lastSpace) {
                out.push_back(L' ');
                lastSpace = true;
            }
            continue;
        }
        if (c < 0x20 || c == 0x7f) continue;
        out.push_back(c);
        lastSpace = false;
        if (out.size() >= 96) break;
    }
    while (!out.empty() && out.back() == L' ') out.pop_back();
    return out;
}

// Builds a stable palette key from the palette's title and fallback command ID.
// Prefers normalized title so distinct instances of the same class (e.g.
// "素材[所有素材]" vs "素材[3D]") remain independently toggleable.
inline std::wstring MakePaletteKey(const std::wstring& title, std::uint32_t cmdId, std::uintptr_t fallbackViewTag = 0) {
    auto norm = NormalizePaletteTitle(title);
    if (!norm.empty()) return norm;
    wchar_t buf[48]{};
    if (cmdId != 0) {
        swprintf_s(buf, L"cmd:%08X", static_cast<unsigned>(cmdId));
        return buf;
    }
    if (fallbackViewTag != 0) {
        swprintf_s(buf, L"view:%llX", static_cast<unsigned long long>(fallbackViewTag));
        return buf;
    }
    return {};
}

// Percent-encodes delimiters ('%', '|', '=', ';', '\r', '\n', '[', ']') so any
// palette title round-trips losslessly through a single INI value.
inline std::wstring EscapeKeyToken(const std::wstring& key) {
    static constexpr wchar_t kHex[] = L"0123456789ABCDEF";
    std::wstring out;
    out.reserve(key.size() + 8);
    for (wchar_t c : key) {
        const bool needEscape = (c == L'%' || c == L'|' || c == L'=' || c == L';' ||
                                 c == L'[' || c == L']' || c == L'"' || c == L'\'' ||
                                 c < 0x20 || c == 0x7f);
        if (needEscape) {
            out.push_back(L'%');
            out.push_back(kHex[(static_cast<unsigned>(c) >> 4) & 0xFu]);
            out.push_back(kHex[static_cast<unsigned>(c) & 0xFu]);
        } else {
            out.push_back(c);
        }
    }
    return out;
}

inline int HexNibble(wchar_t c) noexcept {
    if (c >= L'0' && c <= L'9') return c - L'0';
    if (c >= L'A' && c <= L'F') return 10 + (c - L'A');
    if (c >= L'a' && c <= L'f') return 10 + (c - L'a');
    return -1;
}

inline std::wstring UnescapeKeyToken(const std::wstring& token) {
    std::wstring out;
    out.reserve(token.size());
    for (size_t i = 0; i < token.size(); ++i) {
        if (token[i] == L'%' && i + 2 < token.size()) {
            const int hi = HexNibble(token[i + 1]);
            const int lo = HexNibble(token[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<wchar_t>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(token[i]);
    }
    return NormalizePaletteTitle(out);
}

struct HiddenPaletteStore {
    std::set<std::wstring> hidden;

    bool IsHidden(const std::wstring& key) const {
        if (key.empty()) return false;
        return hidden.find(key) != hidden.end();
    }

    // Toggles hidden state for `key` and returns the new state (true = hidden).
    // Empty keys are ignored and return false.
    bool Toggle(const std::wstring& key) {
        if (key.empty()) return false;
        auto it = hidden.find(key);
        if (it != hidden.end()) {
            hidden.erase(it);
            return false;
        }
        if (hidden.size() < 256) hidden.insert(key);
        return true;
    }

    bool SetHidden(const std::wstring& key, bool value) {
        if (key.empty()) return false;
        if (value) {
            if (hidden.size() < 256) hidden.insert(key);
            return hidden.find(key) != hidden.end();
        }
        hidden.erase(key);
        return false;
    }

    size_t Count() const noexcept { return hidden.size(); }
    void Clear() { hidden.clear(); }

    std::wstring Serialize() const {
        std::wstring out;
        bool first = true;
        for (const auto& k : hidden) {
            if (k.empty()) continue;
            if (!first) out.push_back(L'|');
            first = false;
            out += EscapeKeyToken(k);
        }
        return out;
    }

    void LoadSerialized(const std::wstring& data) {
        hidden.clear();
        if (data.empty()) return;
        size_t start = 0;
        while (start <= data.size()) {
            size_t sep = data.find(L'|', start);
            std::wstring part = (sep == std::wstring::npos) ? data.substr(start) : data.substr(start, sep - start);
            auto decoded = UnescapeKeyToken(part);
            if (!decoded.empty() && hidden.size() < 256) hidden.insert(std::move(decoded));
            if (sep == std::wstring::npos) break;
            start = sep + 1;
        }
    }
};

// Pure decision gates separating master switch (视觉优化) from per-panel state.
inline bool ShouldInjectPaletteMenu(bool featureActive) noexcept {
    return featureActive;
}

inline bool ShouldHidePaletteScrollbar(bool featureActive, bool paletteHidden) noexcept {
    return featureActive && paletteHidden;
}

inline constexpr int kMinPaletteWidthFloor = 48;

// Reduces a resizable palette booth's minimum width by the width of its hidden
// vertical scrollbar column. Fixed-width toolbars (modeX == 1 or minW >= maxW)
// and palettes without a vertical scrollbar (hiddenBarW <= 0) stay untouched.
inline int ComputeReducedMinWidth(int origMinW, int origMaxW, int modeX,
                                  int hiddenBarW,
                                  int floorMinW = kMinPaletteWidthFloor) noexcept {
    if (hiddenBarW <= 0 || origMinW <= floorMinW) return origMinW;
    if (modeX == 1) return origMinW;
    if (origMaxW > 0 && origMinW >= origMaxW) return origMinW;
    const int reduced = origMinW - hiddenBarW;
    return (reduced < floorMinW) ? floorMinW : reduced;
}

inline int SelectHiddenVerticalBarWidth(bool hasVerticalPW, int pwVBarW,
                                        bool hasVerticalUX, int uxVBarW) noexcept {
    int w = 0;
    if (hasVerticalPW && pwVBarW > w) w = pwVBarW;
    if (hasVerticalUX && uxVBarW > w) w = uxVBarW;
    return (w > 0 && w <= 128) ? w : 0;
}

} // namespace ScrollbarHideMath
