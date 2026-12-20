#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include <HostProfile.h>
#include <HostProfileV2.h>

namespace CspProfileV2 {

// Strict RFC 3629 UTF-8 validator (rejects overlong, truncated, out-of-range, and UTF-16 surrogates) (R07).
inline bool IsValidUtf8(std::string_view sv) noexcept {
    size_t i = 0;
    const size_t n = sv.size();
    while (i < n) {
        const unsigned char b0 = static_cast<unsigned char>(sv[i]);
        if (b0 < 0x80u) {
            ++i;
            continue;
        }
        if (b0 >= 0xC2u && b0 <= 0xDFu) {
            if (i + 1 >= n) return false;
            const unsigned char b1 = static_cast<unsigned char>(sv[i + 1]);
            if ((b1 & 0xC0u) != 0x80u) return false;
            i += 2;
            continue;
        }
        if (b0 >= 0xE0u && b0 <= 0xEFu) {
            if (i + 2 >= n) return false;
            const unsigned char b1 = static_cast<unsigned char>(sv[i + 1]);
            const unsigned char b2 = static_cast<unsigned char>(sv[i + 2]);
            if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u) return false;
            if (b0 == 0xE0u && b1 < 0xA0u) return false; // overlong
            if (b0 == 0xEDu && b1 >= 0xA0u) return false; // UTF-16 surrogate U+D800..U+DFFF
            i += 3;
            continue;
        }
        if (b0 >= 0xF0u && b0 <= 0xF4u) {
            if (i + 3 >= n) return false;
            const unsigned char b1 = static_cast<unsigned char>(sv[i + 1]);
            const unsigned char b2 = static_cast<unsigned char>(sv[i + 2]);
            const unsigned char b3 = static_cast<unsigned char>(sv[i + 3]);
            if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u) return false;
            if (b0 == 0xF0u && b1 < 0x90u) return false; // overlong
            if (b0 == 0xF4u && b1 > 0x8Fu) return false; // > U+10FFFF
            i += 4;
            continue;
        }
        return false;
    }
    return true;
}

template <typename UInt>
inline bool ParseUnsignedDecimalC(std::string_view sv, UInt& out) noexcept {
    if (sv.empty()) return false;
    UInt v = 0;
    const auto res = std::from_chars(sv.data(), sv.data() + sv.size(), v, 10);
    if (res.ec != std::errc{} || res.ptr != sv.data() + sv.size()) return false;
    out = v;
    return true;
}

// ============================================================================
// Compact Zero-Dependency Strict JSON Parser (C++17)
// ============================================================================
struct JsonValue {
    enum class Type : uint8_t { Null, Bool, Int, Double, String, Array, Object };
    Type type = Type::Null;
    bool boolVal = false;
    int64_t intVal = 0;
    double doubleVal = 0.0;
    std::string strVal;
    std::vector<JsonValue> arrVal;
    std::map<std::string, JsonValue> objVal;

    bool IsNull() const noexcept { return type == Type::Null; }
    bool IsBool() const noexcept { return type == Type::Bool; }
    bool IsInt() const noexcept { return type == Type::Int; }
    bool IsNumber() const noexcept { return type == Type::Int || type == Type::Double; }
    bool IsString() const noexcept { return type == Type::String; }
    bool IsArray() const noexcept { return type == Type::Array; }
    bool IsObject() const noexcept { return type == Type::Object; }

    const JsonValue* Field(const char* key) const noexcept {
        if (type != Type::Object || !key) return nullptr;
        const auto it = objVal.find(key);
        return it != objVal.end() ? &it->second : nullptr;
    }
};

class JsonParser {
public:
    explicit JsonParser(std::string_view input) noexcept : s_(input), pos_(0) {}
    explicit JsonParser(const char* input) noexcept : s_(input ? input : ""), pos_(0) {}
    explicit JsonParser(const std::string& input) noexcept : s_(input), pos_(0) {}
    explicit JsonParser(std::string&& input) noexcept : owned_(std::move(input)), s_(owned_), pos_(0) {}
    JsonParser(const JsonParser&) = delete;
    JsonParser& operator=(const JsonParser&) = delete;

    bool Parse(JsonValue& out, std::string* err = nullptr) {
        SkipWs();
        if (!ParseValue(out, 0, err)) return false;
        SkipWs();
        if (pos_ != s_.size()) {
            SetErr(err, "trailing characters after JSON root");
            return false;
        }
        return true;
    }

private:
    std::string owned_;
    std::string_view s_;
    size_t pos_;

    static void SetErr(std::string* err, const char* msg) {
        if (err && err->empty()) *err = msg;
    }

    void SkipWs() noexcept {
        while (pos_ < s_.size()) {
            const unsigned char c = static_cast<unsigned char>(s_[pos_]);
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') ++pos_;
            else break;
        }
    }

    bool Match(const char* lit) noexcept {
        const size_t n = std::strlen(lit);
        if (pos_ + n > s_.size() || std::memcmp(s_.data() + pos_, lit, n) != 0) return false;
        pos_ += n;
        return true;
    }

    static bool ParseHex4(const char* p, uint32_t& out) noexcept {
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = p[i];
            uint32_t d = 0;
            if (c >= '0' && c <= '9') d = static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') d = static_cast<uint32_t>(10 + (c - 'a'));
            else if (c >= 'A' && c <= 'F') d = static_cast<uint32_t>(10 + (c - 'A'));
            else return false;
            v = (v << 4) | d;
        }
        out = v;
        return true;
    }

    static void AppendUtf8(std::string& out, uint32_t cp) {
        if (cp <= 0x7Fu) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FFu) {
            out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0xFFFFu) {
            out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0x10FFFFu) {
            out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }

    bool ParseString(std::string& out, std::string* err) {
        if (pos_ >= s_.size() || s_[pos_] != '"') {
            SetErr(err, "expected string");
            return false;
        }
        ++pos_;
        out.clear();
        while (pos_ < s_.size()) {
            const unsigned char c = static_cast<unsigned char>(s_[pos_++]);
            if (c == '"') return true;
            if (c < 0x20u) {
                SetErr(err, "unescaped control character in string");
                return false;
            }
            if (c == '\\') {
                if (pos_ >= s_.size()) {
                    SetErr(err, "unterminated escape sequence");
                    return false;
                }
                const char esc = s_[pos_++];
                switch (esc) {
                case '"':  out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/':  out.push_back('/'); break;
                case 'b':  out.push_back('\b'); break;
                case 'f':  out.push_back('\f'); break;
                case 'n':  out.push_back('\n'); break;
                case 'r':  out.push_back('\r'); break;
                case 't':  out.push_back('\t'); break;
                case 'u': {
                    if (pos_ + 4 > s_.size()) {
                        SetErr(err, "truncated \\u escape");
                        return false;
                    }
                    uint32_t cp = 0;
                    if (!ParseHex4(s_.data() + pos_, cp)) {
                        SetErr(err, "invalid \\u hex escape");
                        return false;
                    }
                    pos_ += 4;
                    // R07: Strict UTF-16 surrogate validation (reject lone low/high & malformed pairs)
                    if (cp >= 0xDC00u && cp <= 0xDFFFu) {
                        SetErr(err, "lone low UTF-16 surrogate in \\u escape");
                        return false;
                    }
                    if (cp >= 0xD800u && cp <= 0xDBFFu) {
                        if (pos_ + 6 > s_.size() || s_[pos_] != '\\' || s_[pos_ + 1] != 'u') {
                            SetErr(err, "lone high UTF-16 surrogate in \\u escape");
                            return false;
                        }
                        uint32_t low = 0;
                        if (!ParseHex4(s_.data() + pos_ + 2, low) || low < 0xDC00u || low > 0xDFFFu) {
                            SetErr(err, "invalid low UTF-16 surrogate pair in \\u escape");
                            return false;
                        }
                        pos_ += 6;
                        cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                    }
                    AppendUtf8(out, cp);
                    break;
                }
                default:
                    SetErr(err, "invalid escape sequence");
                    return false;
                }
            } else if (c >= 0x80u) {
                // R07: Validate unescaped raw UTF-8 multibyte sequence
                const size_t seqStart = pos_ - 1;
                size_t seqLen = 0;
                if (c >= 0xC2u && c <= 0xDFu) seqLen = 2;
                else if (c >= 0xE0u && c <= 0xEFu) seqLen = 3;
                else if (c >= 0xF0u && c <= 0xF4u) seqLen = 4;
                else {
                    SetErr(err, "invalid UTF-8 lead byte in string");
                    return false;
                }
                if (seqStart + seqLen > s_.size()) {
                    SetErr(err, "truncated UTF-8 sequence in string");
                    return false;
                }
                const std::string_view seq(s_.data() + seqStart, seqLen);
                if (!IsValidUtf8(seq)) {
                    SetErr(err, "invalid UTF-8 sequence in string");
                    return false;
                }
                out.append(seq.data(), seq.size());
                pos_ = seqStart + seqLen;
            } else {
                out.push_back(static_cast<char>(c));
            }
        }
        SetErr(err, "unterminated string");
        return false;
    }

    bool ParseNumber(JsonValue& out, std::string* err) {
        const size_t start = pos_;
        if (pos_ < s_.size() && s_[pos_] == '-') ++pos_;
        if (pos_ >= s_.size()) {
            SetErr(err, "invalid number");
            return false;
        }
        if (s_[pos_] == '0') {
            ++pos_;
        } else if (s_[pos_] >= '1' && s_[pos_] <= '9') {
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        } else {
            SetErr(err, "invalid number digits");
            return false;
        }
        bool isFloat = false;
        if (pos_ < s_.size() && s_[pos_] == '.') {
            isFloat = true;
            ++pos_;
            if (pos_ >= s_.size() || s_[pos_] < '0' || s_[pos_] > '9') {
                SetErr(err, "invalid fractional number");
                return false;
            }
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            isFloat = true;
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            if (pos_ >= s_.size() || s_[pos_] < '0' || s_[pos_] > '9') {
                SetErr(err, "invalid exponent");
                return false;
            }
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        }
        // R06: Locale-independent number parsing via std::from_chars (immune to LC_NUMERIC)
        const char* first = s_.data() + start;
        const char* last = s_.data() + pos_;
        if (!isFloat) {
            int64_t v = 0;
            const auto ires = std::from_chars(first, last, v, 10);
            if (ires.ec == std::errc{} && ires.ptr == last) {
                out.type = JsonValue::Type::Int;
                out.intVal = v;
                return true;
            }
        }
        double dv = 0.0;
        const auto dres = std::from_chars(first, last, dv);
        if (dres.ec != std::errc{} || dres.ptr != last || !std::isfinite(dv)) {
            SetErr(err, "number out of range");
            return false;
        }
        out.type = JsonValue::Type::Double;
        out.doubleVal = dv;
        return true;
    }

    bool ParseValue(JsonValue& out, int depth, std::string* err) {
        if (depth > 64) {
            SetErr(err, "JSON nesting too deep");
            return false;
        }
        SkipWs();
        if (pos_ >= s_.size()) {
            SetErr(err, "unexpected end of JSON");
            return false;
        }
        const char c = s_[pos_];
        if (c == '"') {
            out.type = JsonValue::Type::String;
            return ParseString(out.strVal, err);
        }
        if (c == '{') {
            ++pos_;
            out.type = JsonValue::Type::Object;
            out.objVal.clear();
            SkipWs();
            if (pos_ < s_.size() && s_[pos_] == '}') {
                ++pos_;
                return true;
            }
            while (true) {
                SkipWs();
                std::string key;
                if (!ParseString(key, err)) return false;
                SkipWs();
                if (pos_ >= s_.size() || s_[pos_] != ':') {
                    SetErr(err, "expected ':' in object");
                    return false;
                }
                ++pos_;
                JsonValue val;
                if (!ParseValue(val, depth + 1, err)) return false;
                out.objVal[std::move(key)] = std::move(val);
                SkipWs();
                if (pos_ >= s_.size()) {
                    SetErr(err, "unterminated object");
                    return false;
                }
                if (s_[pos_] == '}') {
                    ++pos_;
                    return true;
                }
                if (s_[pos_] != ',') {
                    SetErr(err, "expected ',' or '}' in object");
                    return false;
                }
                ++pos_;
            }
        }
        if (c == '[') {
            ++pos_;
            out.type = JsonValue::Type::Array;
            out.arrVal.clear();
            SkipWs();
            if (pos_ < s_.size() && s_[pos_] == ']') {
                ++pos_;
                return true;
            }
            while (true) {
                JsonValue elem;
                if (!ParseValue(elem, depth + 1, err)) return false;
                out.arrVal.push_back(std::move(elem));
                SkipWs();
                if (pos_ >= s_.size()) {
                    SetErr(err, "unterminated array");
                    return false;
                }
                if (s_[pos_] == ']') {
                    ++pos_;
                    return true;
                }
                if (s_[pos_] != ',') {
                    SetErr(err, "expected ',' or ']' in array");
                    return false;
                }
                ++pos_;
            }
        }
        if (c == 't' && Match("true")) {
            out.type = JsonValue::Type::Bool;
            out.boolVal = true;
            return true;
        }
        if (c == 'f' && Match("false")) {
            out.type = JsonValue::Type::Bool;
            out.boolVal = false;
            return true;
        }
        if (c == 'n' && Match("null")) {
            out.type = JsonValue::Type::Null;
            return true;
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            return ParseNumber(out, err);
        }
        SetErr(err, "unexpected token in JSON");
        return false;
    }
};

// ============================================================================
// Parsing Helpers (Hex, Patterns, Enums)
// ============================================================================
inline std::string ToLowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

inline bool IsValidSha256Hex(const std::string& hex) noexcept {
    if (hex.size() != 64) return false;
    for (char c : hex) {
        const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (!ok) return false;
    }
    return true;
}

inline bool ParseU64Value(const JsonValue& v, uint64_t& out) noexcept {
    if (v.IsInt()) {
        if (v.intVal < 0) return false;
        out = static_cast<uint64_t>(v.intVal);
        return true;
    }
    if (v.IsString() && !v.strVal.empty()) {
        const char* p = v.strVal.c_str();
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == '-') return false;
        int base = 10;
        if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
            base = 16;
            p += 2;
        }
        if (*p == '\0') return false;
        char* end = nullptr;
        errno = 0;
        const unsigned long long parsed = std::strtoull(p, &end, base);
        if (errno != 0 || !end) return false;
        while (*end == ' ' || *end == '\t') ++end;
        if (*end != '\0') return false;
        out = static_cast<uint64_t>(parsed);
        return true;
    }
    return false;
}

inline bool ParseU32Value(const JsonValue& v, uint32_t& out) noexcept {
    uint64_t tmp = 0;
    if (!ParseU64Value(v, tmp) || tmp > 0xFFFFFFFFull) return false;
    out = static_cast<uint32_t>(tmp);
    return true;
}

inline bool ParseI32Value(const JsonValue& v, int32_t& out) noexcept {
    if (v.IsInt()) {
        if (v.intVal < INT32_MIN || v.intVal > INT32_MAX) return false;
        out = static_cast<int32_t>(v.intVal);
        return true;
    }
    if (v.IsString() && !v.strVal.empty()) {
        const char* p = v.strVal.c_str();
        while (*p == ' ' || *p == '\t') ++p;
        bool neg = false;
        if (*p == '-') { neg = true; ++p; }
        else if (*p == '+') { ++p; }
        int base = 10;
        if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
            base = 16;
            p += 2;
        }
        if (*p == '\0') return false;
        char* end = nullptr;
        errno = 0;
        const long long parsed = std::strtoll(p, &end, base);
        if (errno != 0 || !end) return false;
        while (*end == ' ' || *end == '\t') ++end;
        if (*end != '\0') return false;
        const long long signedVal = neg ? -parsed : parsed;
        if (signedVal < INT32_MIN || signedVal > INT32_MAX) return false;
        out = static_cast<int32_t>(signedVal);
        return true;
    }
    return false;
}

inline bool ParseHexNibble(char c, uint8_t& out) noexcept {
    if (c >= '0' && c <= '9') { out = static_cast<uint8_t>(c - '0'); return true; }
    if (c >= 'a' && c <= 'f') { out = static_cast<uint8_t>(10 + (c - 'a')); return true; }
    if (c >= 'A' && c <= 'F') { out = static_cast<uint8_t>(10 + (c - 'A')); return true; }
    return false;
}

inline bool ParsePattern(const std::string& pattern, uint8_t outBytes[32], uint8_t outMask[32], uint8_t& outLen) noexcept {
    std::memset(outBytes, 0, 32);
    std::memset(outMask, 0, 32);
    outLen = 0;
    size_t i = 0;
    const size_t n = pattern.size();
    while (i < n) {
        while (i < n && (pattern[i] == ' ' || pattern[i] == '\t' || pattern[i] == ',')) ++i;
        if (i >= n) break;
        if (outLen >= 32) return false;
        if (pattern[i] == '?') {
            if (i + 1 < n && pattern[i + 1] == '?') i += 2;
            else ++i;
            if (i < n && pattern[i] != ' ' && pattern[i] != '\t' && pattern[i] != ',') return false;
            outBytes[outLen] = 0;
            outMask[outLen] = 0;
            ++outLen;
        } else {
            if (i + 1 >= n) return false;
            uint8_t hi = 0, lo = 0;
            if (!ParseHexNibble(pattern[i], hi) || !ParseHexNibble(pattern[i + 1], lo)) return false;
            i += 2;
            if (i < n && pattern[i] != ' ' && pattern[i] != '\t' && pattern[i] != ',') return false;
            outBytes[outLen] = static_cast<uint8_t>((hi << 4) | lo);
            outMask[outLen] = 0xFFu;
            ++outLen;
        }
    }
    return outLen > 0;
}

inline HostFamily ParseHostFamily(const std::string& s) noexcept {
    const std::string low = ToLowerAscii(s);
    if (low == "csp_pro") return HostFamily::CspPro;
    if (low == "csp_ex")  return HostFamily::CspEx;
    if (low == "udm_pro") return HostFamily::UdmPro;
    if (low == "udm_ex")  return HostFamily::UdmEx;
    return HostFamily::Unknown;
}

inline ModuleTier ParseModuleTier(const std::string& s) noexcept {
    const std::string low = ToLowerAscii(s);
    if (low == "t0") return ModuleTier::T0;
    if (low == "t1") return ModuleTier::T1;
    if (low == "t2") return ModuleTier::T2;
    if (low == "t3") return ModuleTier::T3;
    return ModuleTier::T2;
}

inline bool ParseGuardKind(const std::string& s, GuardKind& out) noexcept {
    const std::string low = ToLowerAscii(s);
    if (low == "prologue")   { out = GuardKind::Prologue; return true; }
    if (low == "patchsite")  { out = GuardKind::PatchSite; return true; }
    if (low == "offsetinsn") { out = GuardKind::OffsetInsn; return true; }
    if (low == "callsite")   { out = GuardKind::CallSite; return true; }
    if (low == "dataref")    { out = GuardKind::DataRef; return true; }
    return false;
}

inline GuardSpec MakeExactGuard(uint32_t rva, GuardKind kind, const unsigned char* bytes, size_t len) noexcept {
    GuardSpec g{};
    g.rva = rva;
    g.kind = kind;
    g.len = static_cast<uint8_t>(len > 32 ? 32 : len);
    if (bytes && g.len > 0) {
        std::memcpy(g.bytes, bytes, g.len);
        std::memset(g.mask, 0xFF, g.len);
    }
    return g;
}

// ============================================================================
// Profile v2 JSON Parser
// ============================================================================
inline bool ParseGuardJson(const JsonValue& v, GuardSpec& g, std::string* err) {
    if (!v.IsObject()) {
        if (err) *err = "guard must be an object";
        return false;
    }
    const auto* rvaV = v.Field("rva");
    const auto* patV = v.Field("pattern");
    if (!rvaV || !ParseU32Value(*rvaV, g.rva) || !patV || !patV->IsString()) {
        if (err) *err = "guard missing rva or pattern";
        return false;
    }
    if (!ParsePattern(patV->strVal, g.bytes, g.mask, g.len)) {
        if (err) *err = "guard has invalid pattern";
        return false;
    }
    g.kind = GuardKind::Prologue;
    if (const auto* kindV = v.Field("kind"); kindV && kindV->IsString()) {
        if (!ParseGuardKind(kindV->strVal, g.kind)) {
            if (err) *err = "guard has unknown kind";
            return false;
        }
    }
    g.dispSize = 4;
    if (const auto* doV = v.Field("dispOffset")) {
        uint32_t tmp = 0;
        if (!ParseU32Value(*doV, tmp) || tmp >= 32) {
            if (err) *err = "guard has invalid dispOffset";
            return false;
        }
        g.dispOffset = static_cast<uint8_t>(tmp);
    }
    if (const auto* dsV = v.Field("dispSize")) {
        uint32_t tmp = 0;
        if (!ParseU32Value(*dsV, tmp) || (tmp != 1 && tmp != 4)) {
            if (err) *err = "guard dispSize must be 1 or 4";
            return false;
        }
        g.dispSize = static_cast<uint8_t>(tmp);
    }
    if (const auto* ilV = v.Field("insnLen")) {
        uint32_t tmp = 0;
        if (!ParseU32Value(*ilV, tmp) || tmp > 32) {
            if (err) *err = "guard has invalid insnLen";
            return false;
        }
        g.insnLen = static_cast<uint8_t>(tmp);
    }
    if (const auto* edV = v.Field("expectedDisp")) {
        if (!ParseI32Value(*edV, g.expectedDisp)) {
            if (err) *err = "guard has invalid expectedDisp";
            return false;
        }
    }
    if (const auto* etV = v.Field("expectedTargetRva")) {
        if (!ParseU32Value(*etV, g.expectedTargetRva)) {
            if (err) *err = "guard has invalid expectedTargetRva";
            return false;
        }
    }
    // Support nested plan schema: "offsetCheck": { "insOffset": 3, "expectedDisp": "0x240", "dispSize": 4 }
    if (const auto* ocV = v.Field("offsetCheck"); ocV && ocV->IsObject()) {
        if (const auto* ioV = ocV->Field("insOffset")) {
            uint32_t tmp = 0;
            if (!ParseU32Value(*ioV, tmp) || tmp >= 32) return false;
            g.dispOffset = static_cast<uint8_t>(tmp);
        }
        if (const auto* edV = ocV->Field("expectedDisp")) {
            if (!ParseI32Value(*edV, g.expectedDisp)) return false;
        }
        if (const auto* dsV = ocV->Field("dispSize")) {
            uint32_t tmp = 0;
            if (!ParseU32Value(*dsV, tmp) || (tmp != 1 && tmp != 4)) return false;
            g.dispSize = static_cast<uint8_t>(tmp);
        }
    }
    if (g.kind == GuardKind::OffsetInsn) {
        if (static_cast<size_t>(g.dispOffset) + g.dispSize > g.len) {
            if (err) *err = "offsetInsn dispOffset+dispSize exceeds pattern length";
            return false;
        }
    } else if (g.kind == GuardKind::CallSite || g.kind == GuardKind::DataRef) {
        if (static_cast<size_t>(g.dispOffset) + 4 > g.len || g.expectedTargetRva == 0) {
            if (err) *err = "callSite/dataRef invalid dispOffset or missing expectedTargetRva";
            return false;
        }
    }
    return true;
}

inline bool ParseHostProfileV2Json(const std::string& jsonText, HostProfileV2& out, std::string* err = nullptr) {
    out = HostProfileV2{};
    JsonValue root;
    JsonParser parser(jsonText);
    if (!parser.Parse(root, err) || !root.IsObject()) {
        if (err && err->empty()) *err = "JSON root must be an object";
        return false;
    }

    uint32_t sv = 0;
    if (const auto* svV = root.Field("schemaVersion"); !svV || !ParseU32Value(*svV, sv) || sv != kSchemaVersion) {
        if (err) *err = "unsupported or missing schemaVersion (expected 2)";
        return false;
    }
    out.schemaVersion = sv;

    if (const auto* revV = root.Field("profileRevision"); !revV || !ParseU32Value(*revV, out.profileRevision) || out.profileRevision == 0) {
        if (err) *err = "missing or zero profileRevision";
        return false;
    }

    out.minPluginAbi = kPluginAbiVersion;
    out.maxPluginAbi = kPluginAbiVersion;
    if (const auto* minV = root.Field("minPluginAbi")) {
        if (!ParseU32Value(*minV, out.minPluginAbi)) {
            if (err) *err = "invalid minPluginAbi";
            return false;
        }
    }
    if (const auto* maxV = root.Field("maxPluginAbi")) {
        if (!ParseU32Value(*maxV, out.maxPluginAbi)) {
            if (err) *err = "invalid maxPluginAbi";
            return false;
        }
    }
    if (const auto* foV = root.Field("forceOverride"); foV && foV->IsBool()) {
        out.forceOverride = foV->boolVal;
    }
    if (const auto* gaV = root.Field("generatedAt"); gaV && gaV->IsString()) {
        out.generatedAt = gaV->strVal;
    }

    // host section
    const auto* hostV = root.Field("host");
    if (!hostV || !hostV->IsObject()) {
        if (err) *err = "missing host object";
        return false;
    }
    const auto* shaV = hostV->Field("sha256");
    if (!shaV || !shaV->IsString() || !IsValidSha256Hex(shaV->strVal)) {
        if (err) *err = "missing or invalid host.sha256";
        return false;
    }
    out.host.sha256 = ToLowerAscii(shaV->strVal);
    out.host.profileRevision = out.profileRevision;
    if (const auto* csV = hostV->Field("codeSectionHash"); csV && csV->IsString()) {
        out.host.codeSectionHash = ToLowerAscii(csV->strVal);
    }
    if (const auto* famV = hostV->Field("family"); famV && famV->IsString()) {
        out.host.family = ParseHostFamily(famV->strVal);
    }
    if (const auto* verV = hostV->Field("version"); verV && verV->IsString()) {
        out.host.productVersion = verV->strVal;
    }
    if (const auto* dnV = hostV->Field("displayName"); dnV && dnV->IsString()) {
        out.host.displayName = dnV->strVal;
    }
    if (const auto* pkV = hostV->Field("isPacked"); pkV && pkV->IsBool()) {
        out.host.isPackedHost = pkV->boolVal;
    }

    // resources
    if (const auto* resV = root.Field("resources"); resV && resV->IsObject()) {
        for (const auto& kv : resV->objVal) {
            uint64_t val = 0;
            if (!ParseU64Value(kv.second, val)) {
                if (err) *err = "invalid resource value: " + kv.first;
                return false;
            }
            out.resources[kv.first] = val;
        }
    }

    // vtables
    if (const auto* vtV = root.Field("vtables"); vtV && vtV->IsObject()) {
        for (const auto& kv : vtV->objVal) {
            uint32_t val = 0;
            if (!ParseU32Value(kv.second, val)) {
                if (err) *err = "invalid vtable RVA: " + kv.first;
                return false;
            }
            out.vtables[kv.first] = val;
        }
    }

    // offsets
    if (const auto* offV = root.Field("offsets"); offV && offV->IsObject()) {
        for (const auto& kv : offV->objVal) {
            uint32_t val = 0;
            if (!ParseU32Value(kv.second, val)) {
                if (err) *err = "invalid offset value: " + kv.first;
                return false;
            }
            out.offsets[kv.first] = val;
        }
    }

    // dataRefs
    if (const auto* drV = root.Field("dataRefs"); drV && drV->IsObject()) {
        for (const auto& kv : drV->objVal) {
            if (!kv.second.IsObject()) {
                if (err) *err = "dataRef must be an object: " + kv.first;
                return false;
            }
            DataRefSpec spec{};
            const auto* dataRvaV = kv.second.Field("dataRva");
            const auto* refRvaV = kv.second.Field("refInsnRva");
            const auto* refPatV = kv.second.Field("refPattern");
            const auto* dispOffV = kv.second.Field("dispOffset");
            if (!dataRvaV || !ParseU32Value(*dataRvaV, spec.dataRva) || spec.dataRva == 0) {
                if (err) *err = "dataRef invalid dataRva: " + kv.first;
                return false;
            }
            if (refRvaV && refPatV && refPatV->IsString()) {
                GuardSpec g{};
                g.kind = GuardKind::DataRef;
                g.expectedTargetRva = spec.dataRva;
                g.dispSize = 4;
                if (!ParseU32Value(*refRvaV, g.rva) || !ParsePattern(refPatV->strVal, g.bytes, g.mask, g.len)) {
                    if (err) *err = "dataRef invalid refInsnRva/refPattern: " + kv.first;
                    return false;
                }
                if (dispOffV) {
                    uint32_t tmp = 0;
                    if (!ParseU32Value(*dispOffV, tmp) || tmp + 4 > g.len) {
                        if (err) *err = "dataRef invalid dispOffset: " + kv.first;
                        return false;
                    }
                    g.dispOffset = static_cast<uint8_t>(tmp);
                }
                if (const auto* ilV = kv.second.Field("insnLen")) {
                    uint32_t tmp = 0;
                    if (!ParseU32Value(*ilV, tmp) || tmp > 32) {
                        if (err) *err = "dataRef invalid insnLen: " + kv.first;
                        return false;
                    }
                    g.insnLen = static_cast<uint8_t>(tmp);
                }
                spec.guard = g;
            }
            out.dataRefs[kv.first] = spec;
        }
    }

    // modules
    if (const auto* modsV = root.Field("modules"); modsV && modsV->IsObject()) {
        for (const auto& kv : modsV->objVal) {
            if (!kv.second.IsObject()) {
                if (err) *err = "module entry must be an object: " + kv.first;
                return false;
            }
            ModuleProfile mod{};
            mod.name = kv.first;
            if (const auto* tV = kv.second.Field("tier"); tV && tV->IsString()) {
                mod.tier = ParseModuleTier(tV->strVal);
            }
            if (const auto* verV = kv.second.Field("verified"); verV && verV->IsBool()) {
                mod.verified = verV->boolVal;
            }
            if (const auto* rvasV = kv.second.Field("rvas"); rvasV && rvasV->IsObject()) {
                for (const auto& rkv : rvasV->objVal) {
                    if (rkv.second.IsArray()) {
                        std::vector<uint32_t> arr;
                        arr.reserve(rkv.second.arrVal.size());
                        for (const auto& elem : rkv.second.arrVal) {
                            uint32_t rva = 0;
                            if (!ParseU32Value(elem, rva)) {
                                if (err) *err = "invalid RVA array element in " + kv.first + "." + rkv.first;
                                return false;
                            }
                            arr.push_back(rva);
                        }
                        mod.rvaArrays[rkv.first] = std::move(arr);
                    } else {
                        uint32_t rva = 0;
                        if (!ParseU32Value(rkv.second, rva)) {
                            if (err) *err = "invalid RVA value in " + kv.first + "." + rkv.first;
                            return false;
                        }
                        mod.rvas[rkv.first] = rva;
                    }
                }
            }
            if (const auto* guardsV = kv.second.Field("guards"); guardsV && guardsV->IsArray()) {
                mod.guards.reserve(guardsV->arrVal.size());
                for (const auto& gv : guardsV->arrVal) {
                    GuardSpec g{};
                    if (!ParseGuardJson(gv, g, err)) return false;
                    mod.guards.push_back(g);
                }
            }
            if (const auto* constsV = kv.second.Field("constants"); constsV && constsV->IsObject()) {
                for (const auto& ckv : constsV->objVal) {
                    const auto& cv = ckv.second;
                    if (cv.IsInt()) {
                        mod.intConstants[ckv.first] = cv.intVal;
                    } else if (cv.IsBool()) {
                        mod.intConstants[ckv.first] = cv.boolVal ? 1 : 0;
                    } else if (cv.IsString()) {
                        mod.stringConstants[ckv.first] = cv.strVal;
                    } else if (cv.IsArray()) {
                        bool allInt = true, allStr = true;
                        for (const auto& e : cv.arrVal) {
                            if (!e.IsInt()) allInt = false;
                            if (!e.IsString()) allStr = false;
                        }
                        if (allInt && !cv.arrVal.empty()) {
                            std::vector<int64_t> nums;
                            nums.reserve(cv.arrVal.size());
                            for (const auto& e : cv.arrVal) nums.push_back(e.intVal);
                            mod.intArrayConstants[ckv.first] = std::move(nums);
                        } else if (allStr) {
                            std::vector<std::string> strs;
                            strs.reserve(cv.arrVal.size());
                            for (const auto& e : cv.arrVal) strs.push_back(e.strVal);
                            mod.stringArrayConstants[ckv.first] = std::move(strs);
                        }
                    }
                }
            }
            out.modules[kv.first] = std::move(mod);
        }
    }

    out.rawJsonUtf8 = jsonText;
    return true;
}

// ============================================================================
// Stage B Code-Section Hash 3-State Verification & Official Profile Index (S02)
// ============================================================================
enum class CodeHashState : uint8_t {
    NotConfigured = 0, // Profile omits codeSectionHash (disk SHA-256 + byte guards remain enforced)
    Verified      = 1, // Live .text SHA-256 matched profile.host.codeSectionHash
    Mismatch      = 2, // Live .text SHA-256 or profile hash format mismatched
    ReadFailed    = 3, // Failed to read/hash live .text section
};

inline const char* CodeHashStateName(CodeHashState s) noexcept {
    switch (s) {
    case CodeHashState::NotConfigured: return "not_configured";
    case CodeHashState::Verified:      return "verified";
    case CodeHashState::Mismatch:      return "mismatch";
    case CodeHashState::ReadFailed:    return "read_failed";
    default:                           return "unknown";
    }
}

inline CodeHashState EvaluateCodeSectionHashState(
    const std::string& expectedHash,
    const std::function<bool(std::string&)>& computeRuntimeHashFn,
    std::string* outActualHash = nullptr) noexcept
{
    if (outActualHash) outActualHash->clear();
    if (expectedHash.empty()) {
        return CodeHashState::NotConfigured;
    }
    if (!IsValidSha256Hex(expectedHash)) {
        return CodeHashState::Mismatch;
    }
    std::string computed;
    if (!computeRuntimeHashFn || !computeRuntimeHashFn(computed)) {
        return CodeHashState::ReadFailed;
    }
    if (outActualHash) *outActualHash = computed;
    return (ToLowerAscii(computed) == ToLowerAscii(expectedHash))
               ? CodeHashState::Verified
               : CodeHashState::Mismatch;
}

struct ProfileIndexEntry {
    std::string sha256;
    std::string file;
    uint64_t fileSize = 0;
    std::string fileSha256;
    uint32_t profileRevision = 0;
    uint32_t minPluginAbi = 0;
    uint32_t maxPluginAbi = 0;
};

inline bool ParseProfileIndexJson(
    const std::string& jsonText,
    std::vector<ProfileIndexEntry>& outEntries,
    std::string* err = nullptr)
{
    outEntries.clear();
    JsonValue root;
    JsonParser parser(jsonText);
    if (!parser.Parse(root, err) || !root.IsObject()) {
        if (err && err->empty()) *err = "profile index root must be object";
        return false;
    }
    const auto* arr = root.Field("profiles");
    if (!arr || !arr->IsArray()) {
        if (err) *err = "profile index missing 'profiles' array";
        return false;
    }
    for (const auto& item : arr->arrVal) {
        if (!item.IsObject()) continue;
        ProfileIndexEntry e{};
        const auto* sha = item.Field("sha256");
        const auto* fsha = item.Field("fileSha256");
        const auto* fsz = item.Field("fileSize");
        const auto* rev = item.Field("profileRevision");
        if (!sha || !sha->IsString() || !IsValidSha256Hex(sha->strVal)) continue;
        if (!fsha || !fsha->IsString() || !IsValidSha256Hex(fsha->strVal)) continue;
        if (!fsz || !fsz->IsInt() || fsz->intVal <= 0) continue;
        if (!rev || !rev->IsInt() || rev->intVal <= 0) continue;
        e.sha256 = ToLowerAscii(sha->strVal);
        e.fileSha256 = ToLowerAscii(fsha->strVal);
        e.fileSize = static_cast<uint64_t>(fsz->intVal);
        e.profileRevision = static_cast<uint32_t>(rev->intVal);
        if (const auto* fn = item.Field("file"); fn && fn->IsString()) e.file = fn->strVal;
        if (const auto* mn = item.Field("minPluginAbi"); mn && mn->IsInt() && mn->intVal >= 0) {
            e.minPluginAbi = static_cast<uint32_t>(mn->intVal);
        }
        if (const auto* mx = item.Field("maxPluginAbi"); mx && mx->IsInt() && mx->intVal >= 0) {
            e.maxPluginAbi = static_cast<uint32_t>(mx->intVal);
        }
        outEntries.push_back(std::move(e));
    }
    return !outEntries.empty();
}

inline bool VerifyProfileAgainstIndex(
    const HostProfileV2& profile,
    uint64_t actualFileSize,
    const std::string& actualFileSha256,
    const std::vector<ProfileIndexEntry>& indexEntries,
    std::string* outReason = nullptr) noexcept
{
    const std::string wantHostSha = ToLowerAscii(profile.host.sha256);
    const std::string actualSha = ToLowerAscii(actualFileSha256);
    for (const auto& e : indexEntries) {
        if (e.sha256 != wantHostSha) continue;
        if (e.fileSize != actualFileSize) {
            if (outReason) *outReason = "index_size_mismatch";
            return false;
        }
        if (e.fileSha256 != actualSha) {
            if (outReason) *outReason = "index_digest_mismatch";
            return false;
        }
        if (e.profileRevision != profile.profileRevision) {
            if (outReason) *outReason = "index_revision_mismatch";
            return false;
        }
        if (outReason) *outReason = "index_verified";
        return true;
    }
    if (outReason) *outReason = "index_entry_missing";
    return false;
}

// ============================================================================
// Candidate Selection (S02: Production isolates trusted Install/Builtin from
// local AppData/forceOverride unless explicit dev override is enabled)
// ============================================================================
inline int SourceTieBreakRank(ProfileSource s) noexcept {
    switch (s) {
    case ProfileSource::AppDataJson: return 3;
    case ProfileSource::InstallJson: return 2;
    case ProfileSource::Builtin:     return 1;
    case ProfileSource::ScanCache:   return 0;
    default:                         return -1;
    }
}

inline bool IsCandidateAbiCompatible(const HostProfileV2& p, uint32_t currentAbi = kPluginAbiVersion) noexcept {
    if (p.schemaVersion != kSchemaVersion) return false;
    if (p.profileRevision == 0) return false;
    if (currentAbi < p.minPluginAbi) return false;
    if (p.maxPluginAbi != 0 && currentAbi > p.maxPluginAbi) return false;
    return true;
}

inline const HostProfileV2* SelectBestProfileCandidate(
    const std::vector<HostProfileV2>& candidates,
    const std::string& expectedExeSha256,
    uint32_t currentAbi = kPluginAbiVersion,
    bool allowDevOverride = false) noexcept {
    const std::string wantSha = ToLowerAscii(expectedExeSha256);
    if (!IsValidSha256Hex(wantSha)) return nullptr;

    const HostProfileV2* best = nullptr;
    for (const auto& cand : candidates) {
        if (ToLowerAscii(cand.host.sha256) != wantSha) continue;
        if (!IsCandidateAbiCompatible(cand, currentAbi)) continue;
        // S02: In production mode, local AppData overrides never enter selection;
        // ScanCache is strictly handled via the T1-only fallback path (never competes with official sources).
        if (!allowDevOverride && cand.source == ProfileSource::AppDataJson) continue;
        if (cand.source == ProfileSource::ScanCache) continue;

        const bool candForce = allowDevOverride && cand.forceOverride;
        const bool bestForce = best != nullptr && allowDevOverride && best->forceOverride;

        if (!best) {
            best = &cand;
            continue;
        }
        // Explicit dev forceOverride takes precedence ONLY when dev override is enabled.
        if (candForce != bestForce) {
            if (candForce) best = &cand;
            continue;
        }
        if (candForce && bestForce) {
            const int rc = SourceTieBreakRank(cand.source);
            const int rb = SourceTieBreakRank(best->source);
            if (rc > rb || (rc == rb && cand.profileRevision > best->profileRevision)) {
                best = &cand;
            }
            continue;
        }
        // Normal selection: highest profileRevision wins; tie-break by source rank.
        if (cand.profileRevision > best->profileRevision) {
            best = &cand;
        } else if (cand.profileRevision == best->profileRevision) {
            if (SourceTieBreakRank(cand.source) > SourceTieBreakRank(best->source)) {
                best = &cand;
            }
        }
    }
    return best;
}

// ============================================================================
// S02: Unified Profile Trust / Purpose / Scope Policy & Scan-Cache T1 Boundary
// ============================================================================
inline bool IsAllowedScanCacheT1ModuleName(const std::string& name) noexcept {
    return name == "channelB.idleGate" || name == "channelB.colorPreviewDebounce";
}

inline bool IsAllowedScanCacheT1Module(const std::string& name, const ModuleProfile& mod) noexcept {
    return mod.tier == ModuleTier::T1 && IsAllowedScanCacheT1ModuleName(name);
}

// S02: Strictly sanitizes a ScanCache / live-scanned profile so it can NEVER carry
// non-T1 modules (e.g. channelA.core, brushLab, channelB.menu, T2/T3) or pass raw
// unverified JSON through HostProfileV2View::rawJsonUtf8.
// Returns true ONLY if at least one authorized T1 module remains after sanitization.
inline bool SanitizeScanCacheProfile(
    HostProfileV2& profile,
    std::vector<std::string>* outRejectedModules = nullptr)
{
    if (outRejectedModules) outRejectedModules->clear();
    for (auto it = profile.modules.begin(); it != profile.modules.end(); ) {
        if (!IsAllowedScanCacheT1Module(it->first, it->second)) {
            if (outRejectedModules) outRejectedModules->push_back(it->first);
            it = profile.modules.erase(it);
        } else {
            ++it;
        }
    }
    profile.resources.clear();
    profile.vtables.clear();
    profile.dataRefs.clear();
    profile.offsets.clear();
    profile.forceOverride = false;
    profile.source = ProfileSource::ScanCache;
    // Never forward untrusted scan-cache raw JSON to downstream cross-DLL consumers.
    profile.rawJsonUtf8.clear();
    return !profile.modules.empty();
}

inline void ClassifyProfileTrustAndScope(
    bool hasProfile,
    const HostProfileV2& profile,
    bool allowDevOverride,
    CodeHashState codeHashState,
    ProfileTrustState& outTrust,
    ProfilePurpose& outPurpose,
    uint32_t& outScopeMask,
    bool& outDevOverrideActive) noexcept
{
    outTrust = ProfileTrustState::Untrusted;
    outPurpose = ProfilePurpose::None;
    outScopeMask = kProfileScopeNone;
    outDevOverrideActive = false;
    if (!hasProfile) {
        return;
    }

    switch (profile.source) {
    case ProfileSource::InstallJson:
        if (allowDevOverride && profile.forceOverride) {
            outTrust = ProfileTrustState::DevOverride;
            outPurpose = ProfilePurpose::DevOverride;
            outDevOverrideActive = true;
            outScopeMask = kProfileScopeAllOfficial;
        } else {
            outTrust = ProfileTrustState::VerifiedInstall;
            outPurpose = ProfilePurpose::ProductionOfficial;
            outScopeMask = kProfileScopeAllOfficial;
        }
        break;
    case ProfileSource::Builtin:
        outTrust = ProfileTrustState::CompiledBuiltin;
        outPurpose = ProfilePurpose::ProductionOfficial;
        outScopeMask = kProfileScopeAllOfficial;
        break;
    case ProfileSource::AppDataJson:
        if (allowDevOverride) {
            outTrust = ProfileTrustState::DevOverride;
            outPurpose = ProfilePurpose::DevOverride;
            outDevOverrideActive = true;
            outScopeMask = kProfileScopeAllOfficial;
        } else {
            outTrust = ProfileTrustState::Untrusted;
            outPurpose = ProfilePurpose::None;
            outScopeMask = kProfileScopeNone;
        }
        break;
    case ProfileSource::ScanCache:
        // Strictly T1-only scope even if dev override is enabled.
        outTrust = ProfileTrustState::ScanCacheT1Only;
        outPurpose = ProfilePurpose::RuntimeScanT1Only;
        outScopeMask = kProfileScopeChannelBT1;
        break;
    default:
        outTrust = ProfileTrustState::Untrusted;
        outPurpose = ProfilePurpose::None;
        outScopeMask = kProfileScopeNone;
        break;
    }

    // Stage B hash failure revokes all module scopes cleanly.
    if (codeHashState == CodeHashState::Mismatch || codeHashState == CodeHashState::ReadFailed) {
        outScopeMask = kProfileScopeNone;
    }
}

inline void PopulateHostProfileV2View(
    HostProfileV2View& view,
    bool hasProfile,
    const HostProfileV2& profile,
    bool allowDevOverride,
    CodeHashState codeHashState,
    bool globalSafeMode,
    const std::string& exeSha256,
    const std::string& runtimeCodeHash,
    const std::string& emptyStr,
    ProfileTrustState* outTrust = nullptr,
    ProfilePurpose* outPurpose = nullptr,
    bool* outDevOverrideActive = nullptr) noexcept
{
    ProfileTrustState trust = ProfileTrustState::Untrusted;
    ProfilePurpose purpose = ProfilePurpose::None;
    uint32_t scopeMask = kProfileScopeNone;
    bool devActive = false;
    ClassifyProfileTrustAndScope(hasProfile, profile, allowDevOverride, codeHashState, trust, purpose, scopeMask, devActive);

    const bool exposeProfile = hasProfile && (trust != ProfileTrustState::Untrusted);
    const bool exposeRawJson = exposeProfile &&
                               (trust != ProfileTrustState::ScanCacheT1Only) &&
                               !profile.rawJsonUtf8.empty();

    view.structSize = sizeof(HostProfileV2View);
    view.abiVersion = kPluginAbiVersion;
    view.profileRevision = exposeProfile ? profile.profileRevision : 0u;
    view.source = static_cast<uint32_t>(exposeProfile ? profile.source : ProfileSource::None);
    view.family = static_cast<uint32_t>(exposeProfile ? profile.host.family : HostFamily::Unknown);
    view.isPackedHost = (exposeProfile && profile.host.isPackedHost) ? 1u : 0u;
    view.safeModeActive = globalSafeMode ? 1u : 0u;
    view.hasProfile = exposeProfile ? 1u : 0u;
    view.exeSha256 = exeSha256.c_str();
    view.codeSectionHash = !runtimeCodeHash.empty()
                               ? runtimeCodeHash.c_str()
                               : (exposeProfile ? profile.host.codeSectionHash.c_str() : emptyStr.c_str());
    view.productVersion = exposeProfile ? profile.host.productVersion.c_str() : emptyStr.c_str();
    view.displayName = exposeProfile ? profile.host.displayName.c_str() : emptyStr.c_str();
    view.profilePathUtf8 = exposeProfile ? profile.profilePathUtf8.c_str() : emptyStr.c_str();
    view.rawJsonUtf8 = exposeRawJson ? profile.rawJsonUtf8.c_str() : nullptr;
    view.rawJsonLength = exposeRawJson ? static_cast<uint32_t>(profile.rawJsonUtf8.size()) : 0u;
    view.trustState = static_cast<uint32_t>(trust);
    view.purpose = static_cast<uint32_t>(purpose);
    view.codeHashState = static_cast<uint32_t>(codeHashState);
    view.allowedModuleScopeMask = scopeMask;
    view.reserved[0] = 0u;
    view.reserved[1] = 0u;
    view.reserved[2] = 0u;

    if (outTrust) *outTrust = trust;
    if (outPurpose) *outPurpose = purpose;
    if (outDevOverrideActive) *outDevOverrideActive = devActive;
}

// ============================================================================
// 5-Kind Runtime Guard Verifier (Prologue/PatchSite/OffsetInsn/CallSite/DataRef)
// ============================================================================
using MemReaderFn = std::function<bool(uintptr_t addr, void* out, size_t size)>;

inline bool DefaultProcessMemReader(uintptr_t addr, void* out, size_t size) noexcept {
    if (!addr || !out || !size) return false;
    SIZE_T count = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(addr), out, size, &count) != FALSE && count == size;
}

inline ModuleStatus VerifyGuardAndRead(
    uintptr_t hostBase,
    const GuardSpec& guard,
    const MemReaderFn& reader,
    uint8_t outActual[32] = nullptr) noexcept {
    if (!hostBase || guard.rva == 0 || guard.len == 0 || guard.len > 32) {
        return ModuleStatus::GuardMismatch;
    }
    uint8_t actual[32]{};
    if (!reader(hostBase + guard.rva, actual, guard.len)) {
        return ModuleStatus::GuardMismatch;
    }
    for (uint8_t i = 0; i < guard.len; ++i) {
        if ((actual[i] & guard.mask[i]) != (guard.bytes[i] & guard.mask[i])) {
            return ModuleStatus::GuardMismatch;
        }
    }
    if (guard.kind == GuardKind::OffsetInsn) {
        if (static_cast<size_t>(guard.dispOffset) + guard.dispSize > guard.len) {
            return ModuleStatus::OffsetMismatch;
        }
        int32_t actualDisp = 0;
        if (guard.dispSize == 1) {
            actualDisp = static_cast<int8_t>(actual[guard.dispOffset]);
        } else if (guard.dispSize == 4) {
            std::memcpy(&actualDisp, actual + guard.dispOffset, 4);
        } else {
            return ModuleStatus::OffsetMismatch;
        }
        if (actualDisp != guard.expectedDisp) {
            return ModuleStatus::OffsetMismatch;
        }
    } else if (guard.kind == GuardKind::CallSite || guard.kind == GuardKind::DataRef) {
        if (static_cast<size_t>(guard.dispOffset) + 4 > guard.len || guard.expectedTargetRva == 0) {
            return ModuleStatus::GuardMismatch;
        }
        int32_t rel32 = 0;
        std::memcpy(&rel32, actual + guard.dispOffset, 4);
        const uint8_t nextOff = guard.insnLen ? guard.insnLen : static_cast<uint8_t>(guard.dispOffset + 4);
        const int64_t computed = static_cast<int64_t>(guard.rva) + static_cast<int64_t>(nextOff) + static_cast<int64_t>(rel32);
        if (computed != static_cast<int64_t>(guard.expectedTargetRva)) {
            return ModuleStatus::GuardMismatch;
        }
    }
    if (outActual) {
        std::memcpy(outActual, actual, guard.len);
    }
    return ModuleStatus::Ready;
}

inline ModuleStatus VerifyGuards(
    uintptr_t hostBase,
    const std::vector<GuardSpec>& guards,
    const MemReaderFn& reader,
    uint32_t* failedRvaOut = nullptr) noexcept {
    for (const auto& g : guards) {
        const ModuleStatus st = VerifyGuardAndRead(hostBase, g, reader, nullptr);
        if (st != ModuleStatus::Ready) {
            if (failedRvaOut) *failedRvaOut = g.rva;
            return st;
        }
    }
    return ModuleStatus::Ready;
}

inline ModuleStatus VerifyDataRef(
    uintptr_t hostBase,
    const DataRefSpec& ref,
    const MemReaderFn& reader) noexcept {
    if (ref.dataRva == 0) return ModuleStatus::ProfileMissing;
    if (ref.guard.len == 0) return ModuleStatus::Ready; // No instruction guard specified
    return VerifyGuardAndRead(hostBase, ref.guard, reader, nullptr);
}

// ============================================================================
// Side-Effect-Free Built-in Profile V2 Synthesizer (5 Compiled Hosts)
// ============================================================================
inline CspHost::Kind IdentifyBuiltinKind(const std::string& sha256) noexcept {
    const std::string low = ToLowerAscii(sha256);
    if (low == Csp515::Hash) return CspHost::Kind::Csp515;
    if (low == CspHost::Csp510Hash) return CspHost::Kind::Csp510;
    if (low == CspHost::Csp510OriginalHash) return CspHost::Kind::Csp510Original;
    if (low == Csp501::Hash) return CspHost::Kind::Csp501;
    if (low == CspHost::Udm405Hash) return CspHost::Kind::Udm405;
    return CspHost::Kind::Unknown;
}

inline uint32_t ResolveBuiltinRva(CspHost::Kind kind, uintptr_t canonical510Rva) noexcept {
    if (!canonical510Rva) return 0;
    if (kind == CspHost::Kind::Csp510 || kind == CspHost::Kind::Csp510Original) {
        return static_cast<uint32_t>(canonical510Rva);
    }
    if (kind == CspHost::Kind::Csp515) {
        return static_cast<uint32_t>(Csp515::Rva(canonical510Rva));
    }
    if (kind == CspHost::Kind::Csp501) {
        return static_cast<uint32_t>(Csp501::Rva(canonical510Rva));
    }
    if (kind == CspHost::Kind::Udm405) {
        size_t first = 0;
        size_t last = sizeof(CspHost::Detail::Udm405Map) / sizeof(CspHost::Detail::Udm405Map[0]);
        while (first < last) {
            const size_t mid = first + (last - first) / 2;
            if (CspHost::Detail::Udm405Map[mid].source < canonical510Rva) first = mid + 1;
            else last = mid;
        }
        if (first < sizeof(CspHost::Detail::Udm405Map) / sizeof(CspHost::Detail::Udm405Map[0]) &&
            CspHost::Detail::Udm405Map[first].source == canonical510Rva) {
            return static_cast<uint32_t>(CspHost::Detail::Udm405Map[first].target);
        }
    }
    return 0;
}

inline bool TryBuildBuiltinProfileV2(const std::string& exeSha256, HostProfileV2& out) {
    const CspHost::Kind kind = IdentifyBuiltinKind(exeSha256);
    if (kind == CspHost::Kind::Unknown) return false;

    out = HostProfileV2{};
    out.schemaVersion = kSchemaVersion;
    out.profileRevision = 1;
    out.minPluginAbi = kPluginAbiVersion;
    out.maxPluginAbi = kPluginAbiVersion;
    out.source = ProfileSource::Builtin;
    out.host.sha256 = ToLowerAscii(exeSha256);
    out.host.profileRevision = 1;

    switch (kind) {
    case CspHost::Kind::Csp515:
        out.host.family = HostFamily::CspEx;
        out.host.productVersion = "5.1.5.0";
        out.host.displayName = "CSP 5.1.5";
        break;
    case CspHost::Kind::Csp510:
        out.host.family = HostFamily::CspEx;
        out.host.productVersion = "5.1.0.0";
        out.host.displayName = "CSP 5.1.0";
        break;
    case CspHost::Kind::Csp510Original:
        out.host.family = HostFamily::CspEx;
        out.host.productVersion = "5.1.0.0";
        out.host.displayName = "CSP 5.1.0 (original executable)";
        break;
    case CspHost::Kind::Csp501:
        out.host.family = HostFamily::CspEx;
        out.host.productVersion = "5.0.1.0";
        out.host.displayName = "CSP 5.0.1";
        break;
    case CspHost::Kind::Udm405:
        out.host.family = HostFamily::UdmPro;
        out.host.productVersion = "4.0.5.0";
        out.host.displayName = "UDM PRO 4.0.5";
        break;
    default:
        return false;
    }

    auto R = [kind](uintptr_t c) noexcept -> uint32_t { return ResolveBuiltinRva(kind, c); };

    // Resources
    out.resources["mainMenuHelpItemId"] = (kind == CspHost::Kind::Udm405) ? 0x000d0160u : 0x000d0164u;
    out.resources["workTimeDurationItemId"] =
        (kind == CspHost::Kind::Csp501) ? 0x7a0040u :
        (kind == CspHost::Kind::Udm405) ? 0x790040u : 0x7c0040u;

    // Standard struct offsets
    out.offsets["PWMenuItem.id"] = 0x08;
    out.offsets["PWMenuItem.title"] = 0x10;
    out.offsets["PWMenuItem.mnemonic"] = 0x40;
    out.offsets["PWMenuItem.ellipsis"] = 0x78;
    out.offsets["PWMenuItem.submenu"] = 0xb0;
    out.offsets["PWMenu.begin"] = 0x08;
    out.offsets["PWMenu.end"] = 0x10;
    out.offsets["PWCmdParam.id"] = 0x08;
    out.offsets["PWString.heapPtr"] = 0x08;
    out.offsets["PWString.len"] = 0x18;
    out.offsets["PWString.cap"] = 0x1c;
    out.offsets["PWString.inlineBuf"] = 0x20;
    out.offsets["SharedControl.strongCount"] = 0x08;
    out.offsets["SharedControl.weakCount"] = 0x0c;

    // dataRefs (global variables verified by builtin preflight tables)
    {
        DataRefSpec q{};
        q.dataRva = R(0x555f1c8);
        out.dataRefs["commandQueryEventGlobal"] = q;

        DataRefSpec uiColor{};
        uiColor.dataRva = R(89523344);
        out.dataRefs["uiColorTableGlobal"] = uiColor;

        DataRefSpec frameEv{};
        frameEv.dataRva = R(0x555dd78);
        out.dataRefs["frameEventGlobal"] = frameEv;

        DataRefSpec hwndGlob{};
        hwndGlob.dataRva = R(0x55651a0);
        out.dataRefs["nativeWindowHandleGlobal"] = hwndGlob;
    }

    // 1. channelB.idleGate
    {
        ModuleProfile mod{};
        mod.name = "channelB.idleGate";
        mod.tier = ModuleTier::T1;
        mod.verified = true;
        const uint32_t rReset = R(0x1640770);
        const uint32_t rCmp = R(0x1640607);
        mod.rvas["resetTimer"] = rReset;
        mod.rvas["idleCompare"] = rCmp;
        const unsigned char expected[13] = {0x48,0x89,0x5c,0x24,0x08,0x57,0x48,0x83,0xec,0x50,0x48,0x8b,0xd9};
        const unsigned char idleCompare[10] = {0x48,0xb9,0x00,0xb0,0x8e,0xf0,0x1b,0,0,0};
        mod.guards.push_back(MakeExactGuard(rReset, GuardKind::Prologue, expected, sizeof(expected)));
        mod.guards.push_back(MakeExactGuard(rCmp, GuardKind::PatchSite, idleCompare, sizeof(idleCompare)));
        out.modules[mod.name] = std::move(mod);
    }

    // 2. channelB.workTimeDisplay
    {
        ModuleProfile mod{};
        mod.name = "channelB.workTimeDisplay";
        mod.tier = ModuleTier::T1;
        mod.verified = true;
        const uint32_t rFmt = R(0xa15870);
        mod.rvas["formatWorkTime"] = rFmt;
        mod.rvas["findChild"] = R(0x19ca870);
        mod.rvas["staticSetText"] = R(0x1a1d1f0);
        mod.rvas["pwStringInit"] = R(0x20e6180);
        mod.rvas["pwStringResize"] = R(0x20e7050);
        mod.rvas["pwStringDestroy"] = R(0x20e61b0);
        mod.rvas["sharedRelease"] = R(0x183050);
        const unsigned char display[14] = {0x48,0x89,0x5c,0x24,0x20,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56};
        mod.guards.push_back(MakeExactGuard(rFmt, GuardKind::Prologue, display, sizeof(display)));
        out.modules[mod.name] = std::move(mod);
    }

    // 3. channelB.menu
    {
        ModuleProfile mod{};
        mod.name = "channelB.menu";
        mod.tier = ModuleTier::T1;
        mod.verified = true;
        const uint32_t rLoad = R(0x1a3c6c0);
        const uint32_t rDisp = R(0x1a42520);
        const uint32_t rExec = R(0x1a42370);
        const uint32_t rCat = R(0xf83cb0);
        const uint32_t rTrav = R(0xf81dd0);
        mod.rvas["loadMenu"] = rLoad;
        mod.rvas["dispatch"] = rDisp;
        mod.rvas["execute"] = rExec;
        mod.rvas["buildShortcutCatalog"] = rCat;
        mod.rvas["shortcutTraverse"] = rTrav;
        mod.rvas["shortcutAppendRoot"] = R(0xf81f80);
        mod.rvas["operatorNew"] = R(0x39cc738);
        mod.rvas["menuInit"] = R(0x1a3c150);
        mod.rvas["sharedCreateControl"] = R(0x225d80);
        mod.rvas["sharedRelease"] = R(0x183050);
        mod.rvas["menuItemCreate"] = R(0x1a76440);
        mod.rvas["menuItemSetSubmenu"] = R(0x1a76920);
        mod.rvas["menuInsertItem"] = R(0x1a3c9b0);
        mod.rvas["registerCommand"] = R(0x1b40220);
        mod.rvas["pwStringInit"] = R(0x20e6180);
        mod.rvas["pwStringResize"] = R(0x20e7050);
        mod.rvas["pwStringDestroy"] = R(0x20e61b0);
        mod.rvas["eventGetType"] = R(0x6d2ba0);
        mod.rvas["isCommandEventType"] = R(0x1a3be80);
        mod.rvas["cmdParamUnpack"] = R(0x1a3ba90);
        mod.rvas["cmdParamDestroy"] = R(0x1a3bcb0);
        mod.rvas["cmdParamPack"] = R(0x1a3bdf0);
        mod.rvas["cmdParamSetEnabled"] = R(0x1a3bf30);
        mod.rvas["getAtomId"] = R(0x19e66a0);
        mod.rvas["commandQueryEventGlobal"] = R(0x555f1c8);

        if (kind == CspHost::Kind::Csp515) {
            mod.rvas["makeSeparator"] = 0x1a75730u;
            mod.rvas["setChecked"] = 0x1a3b120u;
            mod.intConstants["enableOklabCommands"] = 1;
            mod.intConstants["enableLayerLabelCommand"] = 1;
            mod.intConstants["enableFlipPivotCommands"] = 1;
        }
        if (kind == CspHost::Kind::Csp510 || kind == CspHost::Kind::Csp510Original) {
            mod.rvas["legacyGettingStarted"] = 0x3b0f30u;
            mod.intConstants["enableLegacyGettingStartedRepair"] = 1;
        }

        const unsigned char menuSig[] = {0x48,0x89,0x5c,0x24,0x20,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56};
        const unsigned char cmdSig[] = {0x40,0x53,0x55,0x56,0x57,0x41,0x54,0x41,0x56,0x41,0x57,0x48,0x81,0xec,0xa0,0,0,0};
        const unsigned char dirSig[] = {0x40,0x55,0x53,0x56,0x57,0x41,0x56,0x48,0x8d,0x6c,0x24,0x90,0x48,0x81,0xec,0x70,0x01,0,0};
        const unsigned char catSig[] = {0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x8d,0xac,0x24,0x58,0xd1,0xff,0xff};
        const unsigned char cat501Sig[] = {0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x8d,0xac,0x24,0x68,0xd2,0xff,0xff};
        const unsigned char travSig[] = {0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x54,0x24,0x10,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57};
        mod.guards.push_back(MakeExactGuard(rLoad, GuardKind::Prologue, menuSig, sizeof(menuSig)));
        mod.guards.push_back(MakeExactGuard(rDisp, GuardKind::Prologue, cmdSig, sizeof(cmdSig)));
        mod.guards.push_back(MakeExactGuard(rExec, GuardKind::Prologue, dirSig, sizeof(dirSig)));
        mod.guards.push_back(MakeExactGuard(
            rCat, GuardKind::Prologue,
            kind == CspHost::Kind::Csp501 ? cat501Sig : catSig,
            kind == CspHost::Kind::Udm405 ? 13 : sizeof(catSig)));
        mod.guards.push_back(MakeExactGuard(rTrav, GuardKind::Prologue, travSig, sizeof(travSig)));
        if (kind == CspHost::Kind::Csp515) {
            const unsigned char makeSep515[] = {0x48,0x89,0x4c,0x24,0x08,0x53,0x48,0x83,0xec,0x20,0x48,0x8b,0xd9,0xb9,0xc0,0x00};
            const unsigned char setChk515[] = {0x89,0x51,0x18,0xc7,0x41,0x1c,0x01,0x00,0x00,0x00,0xc3};
            mod.guards.push_back(MakeExactGuard(0x1a75730u, GuardKind::Prologue, makeSep515, sizeof(makeSep515)));
            mod.guards.push_back(MakeExactGuard(0x1a3b120u, GuardKind::Prologue, setChk515, sizeof(setChk515)));
        }
        out.modules[mod.name] = std::move(mod);
    }

    // 4. channelB.nativeSkin
    {
        ModuleProfile mod{};
        mod.name = "channelB.nativeSkin";
        mod.tier = ModuleTier::T1;
        mod.verified = true;
        mod.rvas["uiColorTable"] = R(89523344);
        mod.rvas["vImageCreate"] = R(0x33b9db0);
        mod.rvas["vImageAlloc"] = R(0x33b9900);
        mod.rvas["contextInit"] = R(0x1ae1330);
        mod.rvas["contextDestroy"] = R(0x1ae1370);
        mod.rvas["contextSetClip"] = R(0x19e2c70);
        mod.rvas["contextAttachImage"] = R(0x1ae86c0);
        mod.rvas["contextFill"] = R(0x1ae3940);
        mod.rvas["tileLock"] = R(0x3436e60);
        mod.rvas["tileUnlock"] = R(0x3436ee0);
        mod.rvas["pwStringInit"] = R(0x20e6180);
        mod.rvas["pwStringDestroy"] = R(0x20e61b0);
        mod.rvas["drawCheckBox"] = R(0x19eaa90);
        mod.rvas["createFrame"] = R(0x1b5eb40);
        mod.rvas["frameDraw"] = R(0x1b5e0c0);
        mod.rvas["getAtomId"] = R(0x19e66a0);
        mod.rvas["frameEventGlobal"] = R(0x555dd78);
        mod.rvas["paramInit"] = R(0x19e30f0);
        mod.rvas["paramDestroy"] = R(0x19e31f0);
        mod.rvas["paramPack"] = R(0x19e33f0);
        mod.rvas["eventInit"] = R(0x19e6e00);
        mod.rvas["eventDestroy"] = R(0x19e6e30);
        mod.intConstants["palettePanelIdx"] = 6;
        mod.intConstants["paletteTextIdx"] = 7;
        mod.intConstants["paletteControlIdx"] = 20;
        mod.intArrayConstants["infoIconRect"] = {60, 40, 92, 72};
        mod.intArrayConstants["checkIconRect"] = {0, 180, 15, 195};
        out.modules[mod.name] = std::move(mod);
    }

    // 5. Batch 1 built-in modules for CSP 5.1.5.0 (same Profile v2 path as external JSON)
    if (kind == CspHost::Kind::Csp515) {
        out.vtables["URLayerListView"] = 0x446efd0u;
        {
            DataRefSpec badgeGlob{};
            badgeGlob.dataRva = 0x540f370u;
            out.dataRefs["badgeIconGlobal"] = badgeGlob;
        }
        // 5A. channelB.colorPreviewDebounce
        {
            ModuleProfile mod{};
            mod.name = "channelB.colorPreviewDebounce";
            mod.tier = ModuleTier::T1;
            mod.verified = true;
            mod.rvas["refreshPreview"] = 0x11b66b0u;
            mod.rvas["nativeWindowHandleGlobal"] = 0x556f4f0u;
            const unsigned char gRefresh[15] = {
                0x48,0x89,0x5c,0x24,0x18, 0x48,0x89,0x74,0x24,0x20, 0x48,0x89,0x4c,0x24,0x08
            };
            mod.guards.push_back(MakeExactGuard(0x11b66b0u, GuardKind::Prologue, gRefresh, sizeof(gRefresh)));
            out.modules[mod.name] = std::move(mod);
        }
        // 5B. channelB.history
        {
            ModuleProfile mod{};
            mod.name = "channelB.history";
            mod.tier = ModuleTier::T2;
            mod.verified = true;
            mod.rvas["editRotateFlipCanvas"]     = 0x05a5d70u;
            mod.rvas["undoModelNotifyChanged"]   = 0x1bd0c90u;
            mod.rvas["undoModelUndo"]            = 0x1bd11c0u;
            mod.rvas["undoModelUndoN"]           = 0x1bd1430u;
            mod.rvas["undoModelRedo"]            = 0x1bd06d0u;
            mod.rvas["undoModelRedoN"]           = 0x1bd08d0u;
            mod.rvas["undoModelCanUndo"]         = 0x1bce6a0u;
            mod.rvas["undoModelCanRedo"]         = 0x1bce5a0u;
            mod.rvas["undoStackPush"]            = 0x1d4ea20u;
            mod.rvas["undoStackEraseRange"]      = 0x1d4ec70u;
            mod.rvas["undoStackGetUndoAt"]       = 0x1d4e880u;
            mod.rvas["undoStackGetRedoAt"]       = 0x1d4e7a0u;
            mod.rvas["undoModelGetCurrentStack"] = 0x1bcee40u;

            const unsigned char gEdit[12]  = {0x48,0x89,0x5c,0x24,0x18,0x55,0x56,0x57,0x41,0x56,0x41,0x57};
            const unsigned char gNotif[15] = {0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x6c,0x24,0x10,0x4c,0x89,0x4c,0x24,0x20};
            const unsigned char gUndo[15]  = {0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x18,0x48,0x89,0x7c,0x24,0x20};
            const unsigned char gUndoN[15] = {0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x48,0x89,0x7c,0x24,0x20};
            const unsigned char gCan[15]   = {0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x18,0x57,0x48,0x83,0xec,0x40};
            const unsigned char gPush[12]  = {0x48,0x89,0x5c,0x24,0x18,0x48,0x89,0x6c,0x24,0x20,0x56,0x57};
            const unsigned char gErase[15] = {0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x6c,0x24,0x10,0x48,0x89,0x74,0x24,0x18};
            const unsigned char gGetU[14]  = {0x40,0x53,0x48,0x83,0xec,0x20,0x48,0x8b,0xda,0x33,0xd2,0x48,0x89,0x13};
            const unsigned char gGetR[12]  = {0x40,0x53,0x48,0x83,0xec,0x20,0x48,0x8b,0xda,0x45,0x8b,0xc8};
            const unsigned char gCur[15]   = {0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xec,0x30};
            mod.guards.push_back(MakeExactGuard(0x05a5d70u, GuardKind::Prologue, gEdit, sizeof(gEdit)));
            mod.guards.push_back(MakeExactGuard(0x1bd0c90u, GuardKind::Prologue, gNotif, sizeof(gNotif)));
            mod.guards.push_back(MakeExactGuard(0x1bd11c0u, GuardKind::Prologue, gUndo, sizeof(gUndo)));
            mod.guards.push_back(MakeExactGuard(0x1bd1430u, GuardKind::Prologue, gUndoN, sizeof(gUndoN)));
            mod.guards.push_back(MakeExactGuard(0x1bd06d0u, GuardKind::Prologue, gUndo, sizeof(gUndo)));
            mod.guards.push_back(MakeExactGuard(0x1bd08d0u, GuardKind::Prologue, gUndoN, sizeof(gUndoN)));
            mod.guards.push_back(MakeExactGuard(0x1bce6a0u, GuardKind::Prologue, gCan, sizeof(gCan)));
            mod.guards.push_back(MakeExactGuard(0x1bce5a0u, GuardKind::Prologue, gCan, sizeof(gCan)));
            mod.guards.push_back(MakeExactGuard(0x1d4ea20u, GuardKind::Prologue, gPush, sizeof(gPush)));
            mod.guards.push_back(MakeExactGuard(0x1d4ec70u, GuardKind::Prologue, gErase, sizeof(gErase)));
            mod.guards.push_back(MakeExactGuard(0x1d4e880u, GuardKind::Prologue, gGetU, sizeof(gGetU)));
            mod.guards.push_back(MakeExactGuard(0x1d4e7a0u, GuardKind::Prologue, gGetR, sizeof(gGetR)));
            mod.guards.push_back(MakeExactGuard(0x1bcee40u, GuardKind::Prologue, gCur, sizeof(gCur)));
            out.modules[mod.name] = std::move(mod);
        }
        // 5C. channelB.layerLabel
        {
            ModuleProfile mod{};
            mod.name = "channelB.layerLabel";
            mod.tier = ModuleTier::T2;
            mod.verified = true;
            mod.rvas["drawItem"]        = 0x0ab0470u;
            mod.rvas["getFont"]         = 0x0ab64d0u;
            mod.rvas["drawStatusIcons"] = 0x0ab2780u;
            mod.rvas["drawBadgeIcon"]   = 0x0aafb80u;
            mod.rvas["measureText"]     = 0x1a25830u;
            mod.rvas["getBlendName"]    = 0x1be49b0u;
            mod.rvas["viewGetScale"]    = 0x19caa50u;
            mod.rvas["viewInvalidate"]  = 0x19d1d90u;
            mod.rvas["iconGetSize"]     = 0x19e4ac0u;
            mod.rvas["getThemeTone"]    = 0x1a679e0u;
            mod.rvas["pwStrCtor"]       = 0x20eaf40u;
            mod.rvas["pwStrDtor"]       = 0x20eaf70u;
            mod.rvas["pwStrResize"]     = 0x20ebe10u;
            mod.rvas["colorSetRgb"]     = 0x210cfe0u;
            mod.rvas["badgeIconGlobal"] = 0x540f370u;

            const unsigned char gDraw[13] = {0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57};
            const unsigned char gFont[12] = {0x48,0x89,0x5c,0x24,0x18,0x48,0x89,0x4c,0x24,0x08,0x55,0x56};
            const unsigned char gStat[12] = {0x48,0x8b,0xc4,0x4c,0x89,0x40,0x18,0x48,0x89,0x50,0x10,0x55};
            const unsigned char gBadg[12] = {0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41};
            const unsigned char gMeas[12] = {0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x18,0x57,0x48};
            const unsigned char gBlnd[12] = {0x48,0x89,0x5c,0x24,0x08,0x57,0x48,0x83,0xec,0x30,0x48,0x8b};
            const unsigned char gScal[12] = {0x48,0x89,0x5c,0x24,0x08,0x57,0x48,0x83,0xec,0x40,0x48,0x8b};
            const unsigned char gInv[12]  = {0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x7c,0x24,0x18,0x55,0x48};
            const unsigned char gIcoS[12] = {0x40,0x53,0x48,0x83,0xec,0x20,0x48,0x8b,0x09,0x48,0x8b,0xda};
            const unsigned char gTone[12] = {0x48,0x83,0xec,0x38,0xe8,0x37,0xfe,0xff,0xff,0x48,0x8b,0x48};
            const unsigned char gSC[12]   = {0x40,0x53,0x48,0x83,0xec,0x20,0x48,0x8d,0x05,0xf3,0xe9,0x4e};
            const unsigned char gSD[12]   = {0x40,0x53,0x48,0x83,0xec,0x20,0x48,0x8d,0x05,0xc3,0xe9,0x4e};
            const unsigned char gSR[12]   = {0x48,0x89,0x5c,0x24,0x18,0x55,0x56,0x57,0x41,0x56,0x41,0x57};
            const unsigned char gClr[12]  = {0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48};
            mod.guards.push_back(MakeExactGuard(0x0ab0470u, GuardKind::Prologue, gDraw, sizeof(gDraw)));
            mod.guards.push_back(MakeExactGuard(0x0ab64d0u, GuardKind::Prologue, gFont, sizeof(gFont)));
            mod.guards.push_back(MakeExactGuard(0x0ab2780u, GuardKind::Prologue, gStat, sizeof(gStat)));
            mod.guards.push_back(MakeExactGuard(0x0aafb80u, GuardKind::Prologue, gBadg, sizeof(gBadg)));
            mod.guards.push_back(MakeExactGuard(0x1a25830u, GuardKind::Prologue, gMeas, sizeof(gMeas)));
            mod.guards.push_back(MakeExactGuard(0x1be49b0u, GuardKind::Prologue, gBlnd, sizeof(gBlnd)));
            mod.guards.push_back(MakeExactGuard(0x19caa50u, GuardKind::Prologue, gScal, sizeof(gScal)));
            mod.guards.push_back(MakeExactGuard(0x19d1d90u, GuardKind::Prologue, gInv, sizeof(gInv)));
            mod.guards.push_back(MakeExactGuard(0x19e4ac0u, GuardKind::Prologue, gIcoS, sizeof(gIcoS)));
            mod.guards.push_back(MakeExactGuard(0x1a679e0u, GuardKind::Prologue, gTone, sizeof(gTone)));
            mod.guards.push_back(MakeExactGuard(0x20eaf40u, GuardKind::Prologue, gSC, sizeof(gSC)));
            mod.guards.push_back(MakeExactGuard(0x20eaf70u, GuardKind::Prologue, gSD, sizeof(gSD)));
            mod.guards.push_back(MakeExactGuard(0x20ebe10u, GuardKind::Prologue, gSR, sizeof(gSR)));
            mod.guards.push_back(MakeExactGuard(0x210cfe0u, GuardKind::Prologue, gClr, sizeof(gClr)));
            out.modules[mod.name] = std::move(mod);
        }
    }

    return true;
}

// ============================================================================
// Typed Binding Extractors (Works identically for Builtin & External JSON)
// ============================================================================
inline const GuardSpec* FindGuardForRva(const ModuleProfile& mod, uint32_t rva) noexcept {
    if (!rva) return nullptr;
    for (const auto& g : mod.guards) {
        if (g.rva == rva) return &g;
    }
    return nullptr;
}

inline bool ExtractIdleGateBinding(const HostProfileV2& profile, IdleGateBinding& out) {
    out = IdleGateBinding{};
    const auto* mod = profile.Module("channelB.idleGate");
    if (!mod || !mod->verified) return false;
    out.rvaResetTimer = mod->Rva("resetTimer");
    out.rvaIdleCompare = mod->Rva("idleCompare");
    if (!out.rvaResetTimer || !out.rvaIdleCompare) return false;
    const auto* gReset = FindGuardForRva(*mod, out.rvaResetTimer);
    const auto* gCmp = FindGuardForRva(*mod, out.rvaIdleCompare);
    if (!gReset || !gCmp) return false;
    out.guardReset = *gReset;
    out.guardCompare = *gCmp;
    for (const auto& g : mod->guards) {
        if (g.rva != out.rvaResetTimer && g.rva != out.rvaIdleCompare) {
            out.extraGuards.push_back(g);
        }
    }
    out.present = true;
    return true;
}

inline bool ExtractWorkTimeDisplayBinding(const HostProfileV2& profile, WorkTimeDisplayBinding& out) {
    out = WorkTimeDisplayBinding{};
    const auto* mod = profile.Module("channelB.workTimeDisplay");
    if (!mod || !mod->verified) return false;
    out.rvaFormatWorkTime = mod->Rva("formatWorkTime");
    out.rvaFindChild = mod->Rva("findChild");
    out.rvaStaticSetText = mod->Rva("staticSetText");
    out.rvaPwStringInit = mod->Rva("pwStringInit");
    out.rvaPwStringResize = mod->Rva("pwStringResize");
    out.rvaPwStringDestroy = mod->Rva("pwStringDestroy");
    out.rvaSharedRelease = mod->Rva("sharedRelease");
    out.durationItemId = static_cast<uint32_t>(profile.Resource("workTimeDurationItemId",
        static_cast<uint64_t>(mod->IntConst("durationItemId", 0x7c0040))));
    if (!out.rvaFormatWorkTime || !out.rvaFindChild || !out.rvaStaticSetText ||
        !out.rvaPwStringInit || !out.rvaPwStringResize || !out.rvaPwStringDestroy || !out.rvaSharedRelease) {
        return false;
    }
    const auto* gFmt = FindGuardForRva(*mod, out.rvaFormatWorkTime);
    if (!gFmt) return false;
    out.guardFormat = *gFmt;
    for (const auto& g : mod->guards) {
        if (g.rva != out.rvaFormatWorkTime) out.extraGuards.push_back(g);
    }
    out.present = true;
    return true;
}

inline bool ExtractMenuBinding(const HostProfileV2& profile, MenuBinding& out) {
    out = MenuBinding{};
    const auto* mod = profile.Module("channelB.menu");
    if (!mod || !mod->verified) return false;
    out.rvaLoadMenu = mod->Rva("loadMenu");
    out.rvaDispatch = mod->Rva("dispatch");
    out.rvaExecute = mod->Rva("execute");
    out.rvaBuildShortcutCatalog = mod->Rva("buildShortcutCatalog");
    out.rvaShortcutTraverse = mod->Rva("shortcutTraverse");
    out.rvaShortcutAppendRoot = mod->Rva("shortcutAppendRoot");
    out.rvaOperatorNew = mod->Rva("operatorNew");
    out.rvaMenuInit = mod->Rva("menuInit");
    out.rvaSharedCreateControl = mod->Rva("sharedCreateControl");
    out.rvaSharedRelease = mod->Rva("sharedRelease");
    out.rvaMenuItemCreate = mod->Rva("menuItemCreate");
    out.rvaMenuItemSetSubmenu = mod->Rva("menuItemSetSubmenu");
    out.rvaMenuInsertItem = mod->Rva("menuInsertItem");
    out.rvaRegisterCommand = mod->Rva("registerCommand");
    out.rvaPwStringInit = mod->Rva("pwStringInit");
    out.rvaPwStringResize = mod->Rva("pwStringResize");
    out.rvaPwStringDestroy = mod->Rva("pwStringDestroy");
    out.rvaEventGetType = mod->Rva("eventGetType");
    out.rvaIsCommandEventType = mod->Rva("isCommandEventType");
    out.rvaCmdParamUnpack = mod->Rva("cmdParamUnpack");
    out.rvaCmdParamDestroy = mod->Rva("cmdParamDestroy");
    out.rvaCmdParamPack = mod->Rva("cmdParamPack");
    out.rvaCmdParamSetEnabled = mod->Rva("cmdParamSetEnabled");
    out.rvaGetAtomId = mod->Rva("getAtomId");

    if (const auto* dr = profile.DataRef("commandQueryEventGlobal")) {
        out.rvaCommandQueryEventGlobal = dr->dataRva;
        if (dr->guard.len > 0) {
            out.hasGuardQueryEventGlobal = true;
            out.guardQueryEventGlobal = dr->guard;
        }
    }
    if (!out.rvaCommandQueryEventGlobal) {
        out.rvaCommandQueryEventGlobal = mod->Rva("commandQueryEventGlobal");
    }

    if (!out.rvaLoadMenu || !out.rvaDispatch || !out.rvaExecute || !out.rvaBuildShortcutCatalog ||
        !out.rvaShortcutTraverse || !out.rvaShortcutAppendRoot || !out.rvaOperatorNew ||
        !out.rvaMenuInit || !out.rvaSharedCreateControl || !out.rvaSharedRelease ||
        !out.rvaMenuItemCreate || !out.rvaMenuItemSetSubmenu || !out.rvaMenuInsertItem ||
        !out.rvaRegisterCommand || !out.rvaPwStringInit || !out.rvaPwStringResize ||
        !out.rvaPwStringDestroy || !out.rvaEventGetType || !out.rvaIsCommandEventType ||
        !out.rvaCmdParamUnpack || !out.rvaCmdParamDestroy || !out.rvaCmdParamPack ||
        !out.rvaCmdParamSetEnabled || !out.rvaGetAtomId || !out.rvaCommandQueryEventGlobal) {
        return false;
    }

    // Optional helpers
    out.rvaMakeSeparator = mod->Rva("makeSeparator");
    out.rvaSetChecked = mod->Rva("setChecked");
    out.rvaLegacyGettingStarted = mod->Rva("legacyGettingStarted");

    // Resources & offsets
    out.helpItemId = static_cast<uint32_t>(profile.Resource("mainMenuHelpItemId", 0x000d0164u));
    out.offItemId = static_cast<uint16_t>(profile.Offset("PWMenuItem.id", 0x08));
    out.offItemTitle = static_cast<uint16_t>(profile.Offset("PWMenuItem.title", 0x10));
    out.offItemMnemonic = static_cast<uint16_t>(profile.Offset("PWMenuItem.mnemonic", 0x40));
    out.offItemEllipsis = static_cast<uint16_t>(profile.Offset("PWMenuItem.ellipsis", 0x78));
    out.offItemSubmenu = static_cast<uint16_t>(profile.Offset("PWMenuItem.submenu", 0xb0));
    out.offMenuBegin = static_cast<uint16_t>(profile.Offset("PWMenu.begin", 0x08));
    out.offMenuEnd = static_cast<uint16_t>(profile.Offset("PWMenu.end", 0x10));
    out.offCmdParamId = static_cast<uint16_t>(profile.Offset("PWCmdParam.id", 0x08));
    out.offPwStringHeapPtr = static_cast<uint16_t>(profile.Offset("PWString.heapPtr", 0x08));
    out.offPwStringLen = static_cast<uint16_t>(profile.Offset("PWString.len", 0x18));
    out.offPwStringInlineBuf = static_cast<uint16_t>(profile.Offset("PWString.inlineBuf", 0x20));

    // Capabilities: driven by profile constants or verified peer modules
    const auto* oklabMod = profile.Module("channelA.oklab");
    const auto* llMod = profile.Module("channelB.layerLabel");
    const auto* flipMod = profile.Module("channelB.canvasFlip");
    out.capOklabCommands = (mod->IntConst("enableOklabCommands", 0) != 0) || (oklabMod && oklabMod->verified);
    out.capLayerLabelCommand = (mod->IntConst("enableLayerLabelCommand", 0) != 0) || (llMod && llMod->verified);
    out.capFlipPivotCommands = (mod->IntConst("enableFlipPivotCommands", 0) != 0) || (flipMod && flipMod->verified);
    out.capLegacyGettingStartedRepair = (mod->IntConst("enableLegacyGettingStartedRepair", 0) != 0) && (out.rvaLegacyGettingStarted != 0);

    // Required hook guards
    const auto* gLoad = FindGuardForRva(*mod, out.rvaLoadMenu);
    const auto* gDisp = FindGuardForRva(*mod, out.rvaDispatch);
    const auto* gExec = FindGuardForRva(*mod, out.rvaExecute);
    const auto* gCat = FindGuardForRva(*mod, out.rvaBuildShortcutCatalog);
    const auto* gTrav = FindGuardForRva(*mod, out.rvaShortcutTraverse);
    if (!gLoad || !gDisp || !gExec || !gCat || !gTrav) return false;
    out.guardLoadMenu = *gLoad;
    out.guardDispatch = *gDisp;
    out.guardExecute = *gExec;
    out.guardShortcutCatalog = *gCat;
    out.guardShortcutTraverse = *gTrav;

    if (out.rvaMakeSeparator) {
        if (const auto* gSep = FindGuardForRva(*mod, out.rvaMakeSeparator)) {
            out.hasGuardMakeSeparator = true;
            out.guardMakeSeparator = *gSep;
        }
    }
    if (out.rvaSetChecked) {
        if (const auto* gChk = FindGuardForRva(*mod, out.rvaSetChecked)) {
            out.hasGuardSetChecked = true;
            out.guardSetChecked = *gChk;
        }
    }
    const uint32_t rvaBuildFilterPluginMenu = mod->Rva("buildFilterPluginMenu");
    for (const auto& g : mod->guards) {
        if (g.rva != out.rvaLoadMenu && g.rva != out.rvaDispatch && g.rva != out.rvaExecute &&
            g.rva != out.rvaBuildShortcutCatalog && g.rva != out.rvaShortcutTraverse &&
            g.rva != out.rvaMakeSeparator && g.rva != out.rvaSetChecked &&
            (!rvaBuildFilterPluginMenu || g.rva != rvaBuildFilterPluginMenu)) {
            out.extraGuards.push_back(g);
        }
    }
    out.present = true;
    return true;
}

inline bool ExtractNativeSkinBinding(const HostProfileV2& profile, NativeSkinBinding& out) {
    out = NativeSkinBinding{};
    const auto* mod = profile.Module("channelB.nativeSkin");
    if (!mod || !mod->verified) return false;
    out.rvaUiColorTable = mod->Rva("uiColorTable");
    if (!out.rvaUiColorTable) {
        if (const auto* dr = profile.DataRef("uiColorTableGlobal")) out.rvaUiColorTable = dr->dataRva;
    }
    out.rvaVImageCreate = mod->Rva("vImageCreate");
    out.rvaVImageAlloc = mod->Rva("vImageAlloc");
    out.rvaContextInit = mod->Rva("contextInit");
    out.rvaContextDestroy = mod->Rva("contextDestroy");
    out.rvaContextSetClip = mod->Rva("contextSetClip");
    out.rvaContextAttachImage = mod->Rva("contextAttachImage");
    out.rvaContextFill = mod->Rva("contextFill");
    out.rvaTileLock = mod->Rva("tileLock");
    out.rvaTileUnlock = mod->Rva("tileUnlock");
    out.rvaPwStringInit = mod->Rva("pwStringInit");
    out.rvaPwStringDestroy = mod->Rva("pwStringDestroy");
    out.rvaDrawCheckBox = mod->Rva("drawCheckBox");
    out.rvaCreateFrame = mod->Rva("createFrame");
    out.rvaFrameDraw = mod->Rva("frameDraw");
    out.rvaGetAtomId = mod->Rva("getAtomId");
    out.rvaFrameEventGlobal = mod->Rva("frameEventGlobal");
    if (!out.rvaFrameEventGlobal) {
        if (const auto* dr = profile.DataRef("frameEventGlobal")) out.rvaFrameEventGlobal = dr->dataRva;
    }
    out.rvaParamInit = mod->Rva("paramInit");
    out.rvaParamDestroy = mod->Rva("paramDestroy");
    out.rvaParamPack = mod->Rva("paramPack");
    out.rvaEventInit = mod->Rva("eventInit");
    out.rvaEventDestroy = mod->Rva("eventDestroy");

    if (!out.rvaUiColorTable || !out.rvaVImageCreate || !out.rvaVImageAlloc ||
        !out.rvaContextInit || !out.rvaContextDestroy || !out.rvaContextSetClip ||
        !out.rvaContextAttachImage || !out.rvaContextFill || !out.rvaTileLock ||
        !out.rvaTileUnlock || !out.rvaPwStringInit || !out.rvaPwStringDestroy ||
        !out.rvaDrawCheckBox || !out.rvaCreateFrame || !out.rvaFrameDraw ||
        !out.rvaGetAtomId || !out.rvaFrameEventGlobal || !out.rvaParamInit ||
        !out.rvaParamDestroy || !out.rvaParamPack || !out.rvaEventInit || !out.rvaEventDestroy) {
        return false;
    }

    out.palettePanelIdx = static_cast<uint32_t>(mod->IntConst("palettePanelIdx", 6));
    out.paletteTextIdx = static_cast<uint32_t>(mod->IntConst("paletteTextIdx", 7));
    out.paletteControlIdx = static_cast<uint32_t>(mod->IntConst("paletteControlIdx", 20));
    if (const auto it = mod->intArrayConstants.find("infoIconRect"); it != mod->intArrayConstants.end() && it->second.size() == 4) {
        for (int i = 0; i < 4; ++i) out.infoIconRect[i] = static_cast<int32_t>(it->second[i]);
    }
    if (const auto it = mod->intArrayConstants.find("checkIconRect"); it != mod->intArrayConstants.end() && it->second.size() == 4) {
        for (int i = 0; i < 4; ++i) out.checkIconRect[i] = static_cast<int32_t>(it->second[i]);
    }
    out.guards = mod->guards;
    out.present = true;
    return true;
}

// ============================================================================
// Crash Guard Sentinel (init.lock + creationTime + per-stage granular blocking)
// ============================================================================
struct CrashGuardLockRecord {
    uint32_t    pid = 0;
    uint64_t    creationTime = 0;
    uint64_t    startTick = 0;
    std::string exeSha256;
    uint32_t    profileRevision = 0;
    std::string stage;
};

using ProcessAliveCheckFn = std::function<bool(uint32_t pid, uint64_t creationTime)>;

inline uint64_t CurrentProcessCreationTime() noexcept {
    FILETIME create{}, exitT{}, kernel{}, user{};
    if (!GetProcessTimes(GetCurrentProcess(), &create, &exitT, &kernel, &user)) return 0;
    return (static_cast<uint64_t>(create.dwHighDateTime) << 32) | static_cast<uint64_t>(create.dwLowDateTime);
}

inline bool DefaultIsProcessAliveWithCreationTime(uint32_t pid, uint64_t expectedCreationTime) noexcept {
    if (!pid) return false;
    if (pid == GetCurrentProcessId()) return true;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) {
        // ERROR_ACCESS_DENIED means a protected process with that PID is running; err on safe side.
        return GetLastError() == ERROR_ACCESS_DENIED;
    }
    DWORD exitCode = 0;
    bool alive = GetExitCodeProcess(h, &exitCode) != FALSE && exitCode == STILL_ACTIVE;
    if (alive && expectedCreationTime != 0) {
        FILETIME create{}, exitT{}, kernel{}, user{};
        if (GetProcessTimes(h, &create, &exitT, &kernel, &user)) {
            const uint64_t actualCreation =
                (static_cast<uint64_t>(create.dwHighDateTime) << 32) | static_cast<uint64_t>(create.dwLowDateTime);
            if (actualCreation != expectedCreationTime) {
                alive = false; // PID was recycled by another process!
            }
        }
    }
    CloseHandle(h);
    return alive;
}

class CrashGuardSentinel {
public:
    static constexpr uint32_t kStageBlockThreshold = 2;
    static constexpr uint32_t kGlobalSafeModeThreshold = 3;

    // R02: Derive deterministic bucket key from (exeSha256, profileRevision) so concurrent or
    // multi-version host runs never wipe or collide with each other's crash statistics.
    static std::wstring MakeBucketKeyW(const std::string& exeSha256, uint32_t profileRevision) {
        const std::string lower = ToLowerAscii(exeSha256);
        std::wstring key;
        const size_t take = (std::min<size_t>)(lower.size(), 16u);
        key.reserve(take + 16);
        for (size_t i = 0; i < take; ++i) {
            const char c = lower[i];
            if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')) {
                key.push_back(static_cast<wchar_t>(c));
            }
        }
        if (key.empty()) key = L"unknown";
        key += L"_r" + std::to_wstring(profileRevision);
        return key;
    }

    bool EvaluateOnStartup(
        const std::wstring& baseLockPath,
        const std::wstring& baseStatePath,
        uint32_t curPid,
        uint64_t curCreationTime,
        uint64_t curStartTick,
        const std::string& exeSha256,
        uint32_t profileRevision,
        const ProcessAliveCheckFn& isAliveFn = DefaultIsProcessAliveWithCreationTime) {
        const std::wstring bucket = MakeBucketKeyW(exeSha256, profileRevision);
        const std::wstring lockDir = ParentDirOf(baseLockPath);
        const std::wstring stateDir = ParentDirOf(baseStatePath);
        baseLockPath_ = baseLockPath;
        bucketDir_ = !lockDir.empty() ? lockDir : stateDir;
        bucketKey_ = bucket;
        ownLockPath_ = CombineDir(bucketDir_,
            L"init-" + bucket + L"-" + std::to_wstring(curPid) + L"-" + std::to_wstring(curCreationTime) + L".lock");
        statePath_ = CombineDir(!stateDir.empty() ? stateDir : bucketDir_,
            L"crash-guard-" + bucket + L".ini");

        curRecord_ = CrashGuardLockRecord{curPid, curCreationTime, curStartTick, ToLowerAscii(exeSha256), profileRevision, "init"};
        stageCrashes_.clear();
        consumedInstances_.clear();
        totalCrashes_ = 0;
        globalSafeMode_ = false;
        recordedCrashOnThisLaunch_ = false;
        lastCrashedStage_.clear();
        lockArmed_ = false;
        lockPersisted_ = false;
        persistedStage_.clear();
        lastFlushFailed_ = false;

        // Cross-process serialized crash merge per bucket (R02).
        ScopedNamedBucketLock bucketGuard(bucket);

        LoadState();
        if (stateSha256_ != curRecord_.exeSha256 || stateRevision_ != curRecord_.profileRevision) {
            stageCrashes_.clear();
            consumedInstances_.clear();
            totalCrashes_ = 0;
            globalSafeMode_ = false;
            stateSha256_ = curRecord_.exeSha256;
            stateRevision_ = curRecord_.profileRevision;
        }

        bool stateDirty = false;
        std::vector<std::wstring> newlyConsumedLocks;
        std::vector<std::wstring> alreadyConsumedLocks;
        auto processLockCandidate = [&](const std::wstring& candPath) {
            if (_wcsicmp(candPath.c_str(), ownLockPath_.c_str()) == 0) {
                return;
            }
            CrashGuardLockRecord prev{};
            if (!ReadLockFile(candPath, prev)) {
                return;
            }
            if (prev.pid == curPid && prev.creationTime == curCreationTime) {
                return;
            }
            const bool stillRunning = isAliveFn ? isAliveFn(prev.pid, prev.creationTime) : false;
            if (!stillRunning &&
                ToLowerAscii(prev.exeSha256) == curRecord_.exeSha256 &&
                prev.profileRevision == curRecord_.profileRevision) {
                const std::string instKey = MakeInstanceKey(prev.pid, prev.creationTime);
                if (HasConsumedInstance(instKey)) {
                    // R02: Crash was already durably persisted in a prior launch whose DeleteFileW failed.
                    // Do NOT double-count; just retry deleting the stale lock file!
                    alreadyConsumedLocks.push_back(candPath);
                    return;
                }
                const std::string badStage = prev.stage.empty() ? std::string("init") : prev.stage;
                stageCrashes_[badStage] += 1;
                totalCrashes_ += 1;
                recordedCrashOnThisLaunch_ = true;
                lastCrashedStage_ = badStage;
                if (totalCrashes_ >= kGlobalSafeModeThreshold) {
                    globalSafeMode_ = true;
                }
                RecordConsumedInstance(instKey);
                stateDirty = true;
                // R02: Defer lock deletion until AFTER SaveState() durably flushes & replaces state file!
                newlyConsumedLocks.push_back(candPath);
            }
        };

        // 1. Scan all per-instance lock files in this bucket: init-<bucket>-*.lock
        const std::wstring pattern = CombineDir(bucketDir_, L"init-" + bucket + L"-*.lock");
        WIN32_FIND_DATAW fd{};
        HANDLE hFind = FindFirstFileW(pattern.c_str(), &fd);
        if (hFind != INVALID_HANDLE_VALUE) {
            do {
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
                    processLockCandidate(CombineDir(bucketDir_, fd.cFileName));
                }
            } while (FindNextFileW(hFind, &fd));
            FindClose(hFind);
        }

        // 2. Also inspect legacy single init.lock path if present (seamless migration from pre-R02)
        if (!baseLockPath_.empty() && _wcsicmp(baseLockPath_.c_str(), ownLockPath_.c_str()) != 0) {
            processLockCandidate(baseLockPath_);
        }

        // Retry deleting locks already durably persisted in a prior launch.
        for (const auto& stalePath : alreadyConsumedLocks) {
            (void)DeleteLockFileImpl(stalePath);
        }

        // R02: Persist new crash counts + consumed instance IDs FIRST; ONLY delete dead locks if SaveState succeeded!
        bool stateSaveOk = true;
        if (stateDirty) {
            stateSaveOk = SaveState();
            if (stateSaveOk) {
                for (const auto& deadPath : newlyConsumedLocks) {
                    (void)DeleteLockFileImpl(deadPath);
                }
            }
        }

        const bool wroteLock = WriteLockFileTimed(ownLockPath_, curRecord_);
        lockArmed_ = wroteLock;
        lockPersisted_ = wroteLock;
        persistedStage_ = wroteLock ? curRecord_.stage : std::string();
        return stateSaveOk && wroteLock;
    }

    bool UpdateStage(const std::string& stage) {
        if (ownLockPath_.empty()) return false;
        // P07: Coalesce duplicate writes ONLY when the exact same stage is ALREADY durably persisted on disk!
        if (lockPersisted_ && persistedStage_ == stage) {
            ++coalescedStageWrites_;
            return true;
        }
        CrashGuardLockRecord candidate = curRecord_;
        candidate.stage = stage;
        const bool ok = WriteLockFileTimed(ownLockPath_, candidate);
        if (ok) {
            curRecord_.stage = stage;
            persistedStage_ = stage;
            lockPersisted_ = true;
            lockArmed_ = true;
        }
        return ok;
    }

    void MarkHealthy() noexcept {
        if (!ownLockPath_.empty()) {
            // R02: Delete ONLY this process instance's own lock file; never touch sibling locks.
            (void)DeleteLockFileImpl(ownLockPath_);
        }
        lockArmed_ = false;
        lockPersisted_ = false;
        persistedStage_.clear();
    }

    const std::wstring& OwnLockPath() const noexcept { return ownLockPath_; }
    const std::wstring& BucketStatePath() const noexcept { return statePath_; }
    bool GlobalSafeMode() const noexcept { return globalSafeMode_; }
    uint32_t TotalCrashes() const noexcept { return totalCrashes_; }
    bool RecordedCrashOnThisLaunch() const noexcept { return recordedCrashOnThisLaunch_; }
    const std::string& LastCrashedStage() const noexcept { return lastCrashedStage_; }
    const std::string& PersistedStage() const noexcept { return persistedStage_; }
    uint32_t StageWriteCount() const noexcept { return stageWriteCount_; }
    uint32_t CoalescedStageWrites() const noexcept { return coalescedStageWrites_; }
    uint64_t TotalStageWriteUs() const noexcept { return totalStageWriteUs_; }
    bool LastFlushFailed() const noexcept { return lastFlushFailed_; }
    void SetSimulateFlushFailureForTests(bool fail) noexcept { simulateFlushFailure_ = fail; }
    void SetSimulateReplaceFailureForTests(bool fail) noexcept { simulateReplaceFailure_ = fail; }
    void SetSimulateDeleteLockFailureForTests(bool fail) noexcept { simulateDeleteLockFailure_ = fail; }

    uint32_t StageCrashCount(const std::string& stage) const noexcept {
        const auto it = stageCrashes_.find(stage);
        return it != stageCrashes_.end() ? it->second : 0;
    }

    bool IsStageBlocked(const std::string& stage, ModuleTier tier = ModuleTier::T2) const noexcept {
        if (globalSafeMode_ && (tier == ModuleTier::T2 || tier == ModuleTier::T3)) return true;
        return StageCrashCount(stage) >= kStageBlockThreshold;
    }

private:
    struct ScopedNamedBucketLock {
        HANDLE hMutex = nullptr;
        bool acquired = false;
        explicit ScopedNamedBucketLock(const std::wstring& bucket) noexcept {
            const std::wstring name = L"Local\\CSPPlus_CrashGuard_" + bucket;
            hMutex = CreateMutexW(nullptr, FALSE, name.c_str());
            if (hMutex) {
                const DWORD w = WaitForSingleObject(hMutex, 2000u);
                acquired = (w == WAIT_OBJECT_0 || w == WAIT_ABANDONED);
            }
        }
        ~ScopedNamedBucketLock() noexcept {
            if (hMutex) {
                if (acquired) ReleaseMutex(hMutex);
                CloseHandle(hMutex);
            }
        }
        ScopedNamedBucketLock(const ScopedNamedBucketLock&) = delete;
        ScopedNamedBucketLock& operator=(const ScopedNamedBucketLock&) = delete;
    };

    std::wstring baseLockPath_;
    std::wstring bucketDir_;
    std::wstring bucketKey_;
    std::wstring ownLockPath_;
    std::wstring statePath_;
    CrashGuardLockRecord curRecord_;
    std::string stateSha256_;
    uint32_t stateRevision_ = 0;
    uint32_t totalCrashes_ = 0;
    bool globalSafeMode_ = false;
    bool recordedCrashOnThisLaunch_ = false;
    std::string lastCrashedStage_;
    std::string persistedStage_;
    std::map<std::string, uint32_t> stageCrashes_;
    std::vector<std::string> consumedInstances_;
    bool lockArmed_ = false;
    bool lockPersisted_ = false;
    uint32_t stageWriteCount_ = 0;
    uint32_t coalescedStageWrites_ = 0;
    uint64_t totalStageWriteUs_ = 0;
    bool lastFlushFailed_ = false;
    bool simulateFlushFailure_ = false;
    bool simulateReplaceFailure_ = false;
    bool simulateDeleteLockFailure_ = false;

    static constexpr size_t kMaxConsumedInstances = 128u;

    static std::string MakeInstanceKey(uint32_t pid, uint64_t creationTime) {
        return std::to_string(pid) + ":" + std::to_string(creationTime);
    }

    bool HasConsumedInstance(const std::string& key) const noexcept {
        for (const auto& k : consumedInstances_) {
            if (k == key) return true;
        }
        return false;
    }

    void RecordConsumedInstance(const std::string& key) {
        if (key.empty() || HasConsumedInstance(key)) return;
        consumedInstances_.push_back(key);
        if (consumedInstances_.size() > kMaxConsumedInstances) {
            consumedInstances_.erase(
                consumedInstances_.begin(),
                consumedInstances_.begin() + static_cast<ptrdiff_t>(consumedInstances_.size() - kMaxConsumedInstances));
        }
    }

    bool DeleteLockFileImpl(const std::wstring& path) const noexcept {
        if (path.empty() || simulateDeleteLockFailure_) return false;
        return DeleteFileW(path.c_str()) != FALSE;
    }

    static std::wstring ParentDirOf(const std::wstring& path) {
        const size_t slash = path.find_last_of(L"\\/");
        return (slash == std::wstring::npos) ? std::wstring() : path.substr(0, slash);
    }

    static std::wstring CombineDir(const std::wstring& dir, const std::wstring& leaf) {
        if (dir.empty()) return leaf;
        if (dir.back() == L'\\' || dir.back() == L'/') return dir + leaf;
        return dir + L"\\" + leaf;
    }

    static bool ReadTextFile(const std::wstring& path, std::string& out) {
        out.clear();
        HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) return false;
        LARGE_INTEGER sz{};
        if (!GetFileSizeEx(f, &sz) || sz.QuadPart <= 0 || sz.QuadPart > 256 * 1024) {
            CloseHandle(f);
            return false;
        }
        out.resize(static_cast<size_t>(sz.QuadPart));
        DWORD read = 0;
        const BOOL ok = ReadFile(f, out.data(), static_cast<DWORD>(out.size()), &read, nullptr);
        CloseHandle(f);
        if (!ok || read != out.size()) {
            out.clear();
            return false;
        }
        return true;
    }

    bool AtomicWriteTextFile(const std::wstring& path, const std::string& text) {
        if (path.empty()) return false;
        lastFlushFailed_ = false;
        const size_t slash = path.find_last_of(L"\\/");
        if (slash != std::wstring::npos) {
            const std::wstring dir = path.substr(0, slash);
            CreateDirectoryW(dir.c_str(), nullptr);
        }
        const std::wstring tmp = path + L".tmp." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(GetCurrentThreadId());
        HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) return false;
        DWORD written = 0;
        const BOOL ok = WriteFile(f, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
        // P07: Check FlushFileBuffers return value explicitly; distinguish flush failure from success.
        const BOOL flushed = (ok && written == text.size())
            ? (simulateFlushFailure_ ? FALSE : FlushFileBuffers(f))
            : FALSE;
        CloseHandle(f);
        if (!ok || written != text.size() || !flushed) {
            if (ok && written == text.size() && !flushed) {
                lastFlushFailed_ = true;
            }
            DeleteFileW(tmp.c_str());
            return false;
        }
        if (simulateReplaceFailure_ ||
            !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            DeleteFileW(tmp.c_str());
            return false;
        }
        return true;
    }

    bool WriteLockFileTimed(const std::wstring& path, const CrashGuardLockRecord& rec) {
        LARGE_INTEGER freq{}, t0{}, t1{};
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&t0);
        std::string text;
        text.reserve(256);
        text += "pid=" + std::to_string(rec.pid) + "\n";
        text += "creationTime=" + std::to_string(rec.creationTime) + "\n";
        text += "startTick=" + std::to_string(rec.startTick) + "\n";
        text += "exeSha256=" + rec.exeSha256 + "\n";
        text += "profileRevision=" + std::to_string(rec.profileRevision) + "\n";
        text += "stage=" + rec.stage + "\n";
        const bool ok = AtomicWriteTextFile(path, text);
        QueryPerformanceCounter(&t1);
        if (freq.QuadPart > 0) {
            totalStageWriteUs_ += static_cast<uint64_t>((t1.QuadPart - t0.QuadPart) * 1000000LL / freq.QuadPart);
        }
        if (ok) {
            ++stageWriteCount_;
        }
        return ok;
    }

    static bool ReadLockFile(const std::wstring& path, CrashGuardLockRecord& out) {
        std::string text;
        if (!ReadTextFile(path, text)) return false;
        out = CrashGuardLockRecord{};
        size_t pos = 0;
        while (pos < text.size()) {
            size_t eol = text.find('\n', pos);
            if (eol == std::string::npos) eol = text.size();
            std::string line = text.substr(pos, eol - pos);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const size_t eq = line.find('=');
            if (eq != std::string::npos) {
                const std::string k = line.substr(0, eq);
                const std::string v = line.substr(eq + 1);
                if (k == "pid") { (void)ParseUnsignedDecimalC(v, out.pid); }
                else if (k == "creationTime") { (void)ParseUnsignedDecimalC(v, out.creationTime); }
                else if (k == "startTick") { (void)ParseUnsignedDecimalC(v, out.startTick); }
                else if (k == "exeSha256") out.exeSha256 = ToLowerAscii(v);
                else if (k == "profileRevision") { (void)ParseUnsignedDecimalC(v, out.profileRevision); }
                else if (k == "stage") out.stage = v;
            }
            pos = eol + 1;
        }
        return out.pid != 0 && !out.exeSha256.empty();
    }

    void LoadState() {
        std::string text;
        if (!ReadTextFile(statePath_, text)) return;
        size_t pos = 0;
        while (pos < text.size()) {
            size_t eol = text.find('\n', pos);
            if (eol == std::string::npos) eol = text.size();
            std::string line = text.substr(pos, eol - pos);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const size_t eq = line.find('=');
            if (eq != std::string::npos) {
                const std::string k = line.substr(0, eq);
                const std::string v = line.substr(eq + 1);
                if (k == "exeSha256") stateSha256_ = ToLowerAscii(v);
                else if (k == "profileRevision") { (void)ParseUnsignedDecimalC(v, stateRevision_); }
                else if (k == "totalCrashes") { (void)ParseUnsignedDecimalC(v, totalCrashes_); }
                else if (k == "globalSafeMode") globalSafeMode_ = (v == "1");
                else if (k.rfind("stage.", 0) == 0 && k.size() > 6) {
                    uint32_t c = 0;
                    if (ParseUnsignedDecimalC(v, c) && c > 0) stageCrashes_[k.substr(6)] = c;
                } else if (k == "consumed" && !v.empty()) {
                    RecordConsumedInstance(v);
                }
            }
            pos = eol + 1;
        }
    }

    bool SaveState() {
        if (statePath_.empty()) return false;
        std::string text;
        text.reserve(512);
        text += "exeSha256=" + stateSha256_ + "\n";
        text += "profileRevision=" + std::to_string(stateRevision_) + "\n";
        text += "totalCrashes=" + std::to_string(totalCrashes_) + "\n";
        text += std::string("globalSafeMode=") + (globalSafeMode_ ? "1\n" : "0\n");
        for (const auto& kv : stageCrashes_) {
            text += "stage." + kv.first + "=" + std::to_string(kv.second) + "\n";
        }
        for (const auto& inst : consumedInstances_) {
            text += "consumed=" + inst + "\n";
        }
        return AtomicWriteTextFile(statePath_, text);
    }
};

} // namespace CspProfileV2
