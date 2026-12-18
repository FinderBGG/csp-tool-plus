#pragma once
#include <cstdint>
#include <string_view>

namespace CspPlusTimeLapse {
inline bool ParseUnsignedDecimal(std::wstring_view text, uint64_t minimum, uint64_t maximum, uint64_t& out) noexcept {
    out = 0;
    if (text.empty()) return false;
    uint64_t value = 0;
    for (wchar_t c : text) {
        if (c < L'0' || c > L'9') return false;
        const uint64_t digit = static_cast<uint64_t>(c - L'0');
        if (value > maximum / 10 || (value == maximum / 10 && digit > maximum % 10)) return false;
        value = value * 10 + digit;
    }
    if (value < minimum) return false;
    out = value;
    return true;
}
} // namespace CspPlusTimeLapse
