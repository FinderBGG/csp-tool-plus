#pragma once
#include "NumericInput.h"
#include <cstdint>
#include <string>
#include <string_view>

namespace CspPlusTimeLapse {

inline constexpr uint64_t kMaxDurationMilliseconds = 86400000ULL;
inline constexpr unsigned kMaxPixels = 8192u;

inline std::wstring FormatAspectLabel(std::wstring_view prototype, unsigned width, unsigned height) {
    const auto first = prototype.find_first_of(L"0123456789");
    if (first == prototype.npos) return {};
    const auto firstEnd = prototype.find_first_not_of(L"0123456789", first);
    if (firstEnd == prototype.npos) return {};
    const auto second = prototype.find_first_of(L"0123456789", firstEnd);
    if (second == prototype.npos) return {};
    auto secondEnd = prototype.find_first_not_of(L"0123456789", second);
    if (secondEnd == prototype.npos) secondEnd = prototype.size();
    return std::wstring(prototype.substr(0, first)) + std::to_wstring(width) +
           std::wstring(prototype.substr(firstEnd, second - firstEnd)) + std::to_wstring(height) +
           std::wstring(prototype.substr(secondEnd));
}

inline bool ParseCappedDecimal(std::wstring_view text, uint64_t cap, uint64_t& value) noexcept {
    value = 0;
    if (text.empty()) return false;
    for (wchar_t c : text) {
        if (c < L'0' || c > L'9') return false;
        const unsigned digit = static_cast<unsigned>(c - L'0');
        if (value > cap / 10 || (value == cap / 10 && digit > cap % 10)) value = cap;
        else value = value * 10 + digit;
    }
    return true;
}

// Host export builder clamps both dimensions to 128 px, then MP4 writer rounds down to even.
inline unsigned EncodedDimension(unsigned pixels) noexcept {
    return pixels < 128u ? 128u : (pixels & ~1u);
}

inline std::wstring FormatMillisecondsText(uint64_t milliseconds) {
    std::wstring result = std::to_wstring(milliseconds / 1000ULL);
    if (const uint64_t fraction = milliseconds % 1000ULL) {
        std::wstring tail = std::to_wstring(1000ULL + fraction).substr(1);
        while (!tail.empty() && tail.back() == L'0') tail.pop_back();
        result += L"." + tail;
    }
    return result;
}

// Host export runs at 30 fps and appends 0.75 s + 2.0 s of still frames.
inline uint64_t FullMilliseconds(uint64_t frames) noexcept {
    constexpr uint64_t limit = (UINT64_MAX - 2850ULL) / 100ULL;
    if (frames / 3ULL > limit) return UINT64_MAX;
    return frames / 3ULL * 100ULL + (frames % 3ULL * 100ULL + 1ULL) / 3ULL + 2750ULL;
}

struct InputField {
    bool duration = false;
    bool all = false;
    bool valid = true;
    uint64_t value = 0;
    unsigned fraction = 0;
    bool clamped = false;
    bool precisionLimited = false;

    void Preset(uint64_t number, bool full = false) noexcept {
        value = number;
        fraction = 0;
        all = duration && full;
        valid = true;
        clamped = false;
        precisionLimited = false;
    }

    bool Edit(std::wstring_view text) noexcept {
        clamped = false;
        precisionLimited = false;
        while (!text.empty() && (text.front() == L' ' || text.front() == L'\t')) text.remove_prefix(1);
        while (!text.empty() && (text.back() == L' ' || text.back() == L'\t')) text.remove_suffix(1);
        if (duration && (text == L"全部" || text == L"All" || text == L"all" || text == L"ALL")) { all = true; valid = true; return true; }
        uint64_t n = 0, f = 0;
        const auto dot = text.find(L'.');
        if (duration && dot != text.npos) {
            const auto tail = text.substr(dot + 1);
            valid = !tail.empty() && tail.size() <= 3 &&
                    ParseUnsignedDecimal(text.substr(0, dot), 1, 86400, n) &&
                    ParseUnsignedDecimal(tail, 0, 999, f);
            if (valid) {
                for (size_t i = tail.size(); i < 3; ++i) f *= 10;
                valid = n < 86400 || f == 0;
            }
        } else {
            valid = ParseUnsignedDecimal(text, duration ? 1 : 2, duration ? 86400 : 8192, n);
        }
        if (valid) {
            value = n;
            fraction = static_cast<unsigned>(f);
            all = false;
        }
        return valid;
    }

    bool EditClamped(std::wstring_view text, uint64_t limit) noexcept {
        clamped = false;
        precisionLimited = false;
        while (!text.empty() && (text.front() == L' ' || text.front() == L'\t')) text.remove_prefix(1);
        while (!text.empty() && (text.back() == L' ' || text.back() == L'\t')) text.remove_suffix(1);
        if (duration && (text == L"全部" || text == L"All" || text == L"all" || text == L"ALL")) { all = true; valid = true; return true; }
        const uint64_t ceiling = duration ? kMaxDurationMilliseconds : kMaxPixels;
        if (limit > ceiling) limit = ceiling;
        uint64_t number = 0, part = 0;
        const auto dot = text.find(L'.');
        const auto whole = text.substr(0, dot);
        valid = ParseCappedDecimal(whole, duration ? limit / 1000 + 1 : limit + 1, number);
        if (dot != text.npos) {
            const auto tail = text.substr(dot + 1);
            valid = valid && duration && !tail.empty();
            for (wchar_t digit : tail) {
                if (digit < L'0' || digit > L'9') valid = false;
            }
            if (valid) {
                valid = ParseUnsignedDecimal(tail.substr(0, 3), 0, 999, part);
                for (size_t i = tail.size(); i < 3; ++i) part *= 10;
                precisionLimited = tail.size() > 3;
            }
        }
        if (!valid) return false;
        uint64_t amount = duration ? number * 1000 + part : number;
        if (amount < (duration ? 1000u : 2u) || limit < (duration ? 1000u : 2u)) {
            valid = false;
            return false;
        }
        clamped = amount > limit;
        if (clamped) amount = limit;
        value = duration ? amount / 1000 : amount;
        fraction = duration ? static_cast<unsigned>(amount % 1000) : 0;
        all = false;
        return true;
    }

    uint64_t Nanoseconds() const noexcept {
        return value * 1000000000ULL + static_cast<uint64_t>(fraction) * 1000000ULL;
    }

    std::wstring Text(bool english = false) const {
        return all ? (english ? L"All" : L"全部")
                   : (duration ? FormatMillisecondsText(value * 1000ULL + fraction) : std::to_wstring(value));
    }
};

} // namespace CspPlusTimeLapse
