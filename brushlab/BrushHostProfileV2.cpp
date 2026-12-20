#include "BrushHostProfileV2.h"
#include "CoreModuleResolve.h"
#include "SemanticAutoResolver.h"
#include "BrushSamplingKernel.h"
#include "WindowScope.h"
#include "region_tail_legacy/BrushSamplingKernel.h"

#include <bcrypt.h>
#include <algorithm>
#include <atomic>
#include <charconv>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string_view>

namespace BrushLabProfileV2 {

namespace {

// ============================================================================
// Minimal, Strict, Zero-Dependency JSON Parser (C++17, depth-bounded)
// ============================================================================
struct JVal {
    enum class Type : uint8_t { Null, Bool, Int, UInt, Double, String, Array, Object };
    Type type = Type::Null;
    bool b = false;
    int64_t i = 0;
    uint64_t u = 0;
    double d = 0.0;
    std::string s;
    std::vector<JVal> arr;
    std::unordered_map<std::string, JVal> obj;

    bool IsObject() const noexcept { return type == Type::Object; }
    bool IsArray() const noexcept { return type == Type::Array; }
    bool IsString() const noexcept { return type == Type::String; }
    bool IsBool() const noexcept { return type == Type::Bool; }

    const JVal* Get(const char* key) const noexcept {
        if (type != Type::Object || !key) return nullptr;
        const auto it = obj.find(key);
        return it != obj.end() ? &it->second : nullptr;
    }
};

class JsonParser {
public:
    JsonParser(const char* data, size_t len) noexcept : p_(data), end_(data + len) {}

    bool Parse(JVal& out) {
        SkipWs();
        if (!ParseValue(out, 0)) return false;
        SkipWs();
        return p_ == end_;
    }

private:
    const char* p_;
    const char* end_;
    static constexpr int kMaxDepth = 64;

    void SkipWs() noexcept {
        while (p_ < end_ && (*p_ == ' ' || *p_ == '\t' || *p_ == '\r' || *p_ == '\n')) ++p_;
    }

    bool ParseValue(JVal& out, int depth) {
        if (depth > kMaxDepth || p_ >= end_) return false;
        const char c = *p_;
        if (c == '{') return ParseObject(out, depth + 1);
        if (c == '[') return ParseArray(out, depth + 1);
        if (c == '"') {
            out = JVal{};
            out.type = JVal::Type::String;
            return ParseString(out.s);
        }
        if (c == 't') return ParseLiteral("true", 4, out, JVal::Type::Bool, true);
        if (c == 'f') return ParseLiteral("false", 5, out, JVal::Type::Bool, false);
        if (c == 'n') return ParseLiteral("null", 4, out, JVal::Type::Null, false);
        if (c == '-' || (c >= '0' && c <= '9')) return ParseNumber(out);
        return false;
    }

    bool ParseLiteral(const char* lit, size_t n, JVal& out, JVal::Type t, bool bval) noexcept {
        if (static_cast<size_t>(end_ - p_) < n || std::memcmp(p_, lit, n) != 0) return false;
        p_ += n;
        out = JVal{};
        out.type = t;
        out.b = bval;
        return true;
    }

    static bool HexNibble(char c, uint32_t& out) noexcept {
        if (c >= '0' && c <= '9') { out = static_cast<uint32_t>(c - '0'); return true; }
        if (c >= 'a' && c <= 'f') { out = static_cast<uint32_t>(10 + (c - 'a')); return true; }
        if (c >= 'A' && c <= 'F') { out = static_cast<uint32_t>(10 + (c - 'A')); return true; }
        return false;
    }

    static bool IsValidUtf8(std::string_view sv) noexcept {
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

    bool ParseHex4(uint32_t& out) noexcept {
        if (end_ - p_ < 4) return false;
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            uint32_t nib = 0;
            if (!HexNibble(p_[i], nib)) return false;
            v = (v << 4) | nib;
        }
        p_ += 4;
        out = v;
        return true;
    }

    bool ParseString(std::string& out) {
        if (p_ >= end_ || *p_ != '"') return false;
        ++p_;
        out.clear();
        while (p_ < end_) {
            const unsigned char ch = static_cast<unsigned char>(*p_++);
            if (ch == '"') return true;
            if (ch < 0x20u) return false;
            if (ch != '\\') {
                if (ch < 0x80u) {
                    out.push_back(static_cast<char>(ch));
                    continue;
                }
                // X02: Strictly validate unescaped raw UTF-8 multibyte sequences
                const char* seqStart = p_ - 1;
                size_t seqLen = 0;
                if (ch >= 0xC2u && ch <= 0xDFu) seqLen = 2;
                else if (ch >= 0xE0u && ch <= 0xEFu) seqLen = 3;
                else if (ch >= 0xF0u && ch <= 0xF4u) seqLen = 4;
                else return false;
                if (static_cast<size_t>(end_ - seqStart) < seqLen) return false;
                if (!IsValidUtf8(std::string_view(seqStart, seqLen))) return false;
                out.append(seqStart, seqLen);
                p_ = seqStart + seqLen;
                continue;
            }
            if (p_ >= end_) return false;
            const char esc = *p_++;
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
                uint32_t cp = 0;
                if (!ParseHex4(cp)) return false;
                // X02: Reject lone low UTF-16 surrogates (0xDC00..0xDFFF)
                if (cp >= 0xDC00u && cp <= 0xDFFFu) return false;
                if (cp >= 0xD800u && cp <= 0xDBFFu) {
                    if (end_ - p_ < 6 || p_[0] != '\\' || p_[1] != 'u') return false;
                    p_ += 2;
                    uint32_t lo = 0;
                    if (!ParseHex4(lo) || lo < 0xDC00u || lo > 0xDFFFu) return false;
                    cp = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
                }
                AppendUtf8(out, cp);
                break;
            }
            default:
                return false;
            }
        }
        return false;
    }

    bool ParseNumber(JVal& out) {
        const char* start = p_;
        bool neg = false;
        if (p_ < end_ && *p_ == '-') { neg = true; ++p_; }
        if (p_ >= end_) return false;
        if (*p_ == '0') {
            ++p_;
        } else if (*p_ >= '1' && *p_ <= '9') {
            while (p_ < end_ && *p_ >= '0' && *p_ <= '9') ++p_;
        } else {
            return false;
        }
        bool isFloat = false;
        if (p_ < end_ && *p_ == '.') {
            isFloat = true;
            ++p_;
            if (p_ >= end_ || *p_ < '0' || *p_ > '9') return false;
            while (p_ < end_ && *p_ >= '0' && *p_ <= '9') ++p_;
        }
        if (p_ < end_ && (*p_ == 'e' || *p_ == 'E')) {
            isFloat = true;
            ++p_;
            if (p_ < end_ && (*p_ == '+' || *p_ == '-')) ++p_;
            if (p_ >= end_ || *p_ < '0' || *p_ > '9') return false;
            while (p_ < end_ && *p_ >= '0' && *p_ <= '9') ++p_;
        }
        // X01: Strictly locale-independent number parsing via std::from_chars (immune to LC_NUMERIC)
        const char* last = p_;
        out = JVal{};
        if (isFloat) {
            double dv = 0.0;
            const auto res = std::from_chars(start, last, dv);
            if (res.ec != std::errc{} || res.ptr != last || !std::isfinite(dv)) return false;
            out.type = JVal::Type::Double;
            out.d = dv;
            return true;
        }
        if (neg) {
            int64_t iv = 0;
            const auto res = std::from_chars(start, last, iv, 10);
            if (res.ec != std::errc{} || res.ptr != last) return false;
            out.type = JVal::Type::Int;
            out.i = iv;
            return true;
        }
        uint64_t uv = 0;
        const auto res = std::from_chars(start, last, uv, 10);
        if (res.ec != std::errc{} || res.ptr != last) return false;
        out.type = JVal::Type::UInt;
        out.u = uv;
        return true;
    }

    bool ParseArray(JVal& out, int depth) {
        ++p_; // '['
        out = JVal{};
        out.type = JVal::Type::Array;
        SkipWs();
        if (p_ < end_ && *p_ == ']') { ++p_; return true; }
        while (p_ < end_) {
            JVal elem;
            if (!ParseValue(elem, depth)) return false;
            out.arr.push_back(std::move(elem));
            SkipWs();
            if (p_ < end_ && *p_ == ',') { ++p_; SkipWs(); continue; }
            if (p_ < end_ && *p_ == ']') { ++p_; return true; }
            return false;
        }
        return false;
    }

    bool ParseObject(JVal& out, int depth) {
        ++p_; // '{'
        out = JVal{};
        out.type = JVal::Type::Object;
        SkipWs();
        if (p_ < end_ && *p_ == '}') { ++p_; return true; }
        while (p_ < end_) {
            std::string key;
            if (!ParseString(key)) return false;
            SkipWs();
            if (p_ >= end_ || *p_ != ':') return false;
            ++p_;
            SkipWs();
            JVal val;
            if (!ParseValue(val, depth)) return false;
            out.obj[std::move(key)] = std::move(val);
            SkipWs();
            if (p_ < end_ && *p_ == ',') { ++p_; SkipWs(); continue; }
            if (p_ < end_ && *p_ == '}') { ++p_; return true; }
            return false;
        }
        return false;
    }
};

// ============================================================================
// Scalar / String / Pattern Parsing Helpers
// ============================================================================
std::string ToLowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

bool ParseHexNibble(char c, uint8_t& out) noexcept {
    if (c >= '0' && c <= '9') { out = static_cast<uint8_t>(c - '0'); return true; }
    if (c >= 'a' && c <= 'f') { out = static_cast<uint8_t>(10 + (c - 'a')); return true; }
    if (c >= 'A' && c <= 'F') { out = static_cast<uint8_t>(10 + (c - 'A')); return true; }
    return false;
}

bool ParseU64(const JVal& v, uint64_t& out) noexcept {
    if (v.type == JVal::Type::UInt) { out = v.u; return true; }
    if (v.type == JVal::Type::Int) {
        if (v.i < 0) return false;
        out = static_cast<uint64_t>(v.i);
        return true;
    }
    if (v.type == JVal::Type::String) {
        const char* p = v.s.data();
        const char* end = p + v.s.size();
        while (p < end && (*p == ' ' || *p == '\t')) ++p;
        while (end > p && (end[-1] == ' ' || end[-1] == '\t')) --end;
        if (p >= end || *p == '-') return false;
        int base = 10;
        if (end - p >= 2 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) { base = 16; p += 2; }
        if (p >= end) return false;
        uint64_t val = 0;
        const auto res = std::from_chars(p, end, val, base);
        if (res.ec != std::errc{} || res.ptr != end) return false;
        out = val;
        return true;
    }
    return false;
}

bool ParseU32(const JVal& v, uint32_t& out) noexcept {
    uint64_t tmp = 0;
    if (!ParseU64(v, tmp) || tmp > 0xFFFFFFFFull) return false;
    out = static_cast<uint32_t>(tmp);
    return true;
}

bool ParseI32(const JVal& v, int32_t& out) noexcept {
    if (v.type == JVal::Type::Int) {
        if (v.i < INT32_MIN || v.i > INT32_MAX) return false;
        out = static_cast<int32_t>(v.i);
        return true;
    }
    if (v.type == JVal::Type::UInt) {
        if (v.u > static_cast<uint64_t>(INT32_MAX)) return false;
        out = static_cast<int32_t>(v.u);
        return true;
    }
    if (v.type == JVal::Type::String) {
        const char* p = v.s.data();
        const char* end = p + v.s.size();
        while (p < end && (*p == ' ' || *p == '\t')) ++p;
        while (end > p && (end[-1] == ' ' || end[-1] == '\t')) --end;
        if (p >= end) return false;
        bool neg = false;
        if (*p == '-') { neg = true; ++p; }
        else if (*p == '+') { ++p; }
        int base = 10;
        if (end - p >= 2 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) { base = 16; p += 2; }
        if (p >= end) return false;
        uint64_t mag = 0;
        const auto res = std::from_chars(p, end, mag, base);
        if (res.ec != std::errc{} || res.ptr != end) return false;
        if (neg) {
            if (mag > 0x80000000ull) return false;
            out = (mag == 0x80000000ull) ? INT32_MIN : -static_cast<int32_t>(mag);
        } else {
            if (mag > static_cast<uint64_t>(INT32_MAX)) return false;
            out = static_cast<int32_t>(mag);
        }
        return true;
    }
    return false;
}

CspProfileV2::HostFamily ParseFamily(const std::string& s) {
    const std::string low = ToLowerAscii(s);
    if (low == "csp_pro") return CspProfileV2::HostFamily::CspPro;
    if (low == "csp_ex")  return CspProfileV2::HostFamily::CspEx;
    if (low == "udm_pro") return CspProfileV2::HostFamily::UdmPro;
    if (low == "udm_ex")  return CspProfileV2::HostFamily::UdmEx;
    return CspProfileV2::HostFamily::Unknown;
}

bool ParseGuardKind(const std::string& s, CspProfileV2::GuardKind& out) {
    const std::string low = ToLowerAscii(s);
    if (low == "prologue")   { out = CspProfileV2::GuardKind::Prologue; return true; }
    if (low == "patchsite")  { out = CspProfileV2::GuardKind::PatchSite; return true; }
    if (low == "offsetinsn") { out = CspProfileV2::GuardKind::OffsetInsn; return true; }
    if (low == "callsite")   { out = CspProfileV2::GuardKind::CallSite; return true; }
    if (low == "dataref")    { out = CspProfileV2::GuardKind::DataRef; return true; }
    return false;
}

bool ParseGuardEntry(const JVal& v, BrushGuardEntry& out) {
    if (!v.IsObject()) return false;
    out = BrushGuardEntry{};
    const JVal* rvaV = v.Get("rva");
    const JVal* patV = v.Get("pattern");
    if (!rvaV || !ParseU32(*rvaV, out.spec.rva) || !out.spec.rva) return false;
    if (!patV || !patV->IsString()) return false;
    if (!ParsePatternString(patV->s, out.spec.bytes, out.spec.mask, out.spec.len)) return false;

    out.spec.kind = CspProfileV2::GuardKind::Prologue;
    if (const JVal* kv = v.Get("kind")) {
        if (!kv->IsString() || !ParseGuardKind(kv->s, out.spec.kind)) return false;
    }
    if (const JVal* av = v.Get("access")) {
        if (av->IsString()) out.isWrite = (ToLowerAscii(av->s) == "write");
    }
    if (const JVal* sv = v.Get("symbol")) {
        if (sv->IsString()) out.symbol = sv->s;
    }
    if (const JVal* cv = v.Get("chained")) {
        if (cv->IsBool()) out.chained = cv->b;
    }
    out.spec.dispSize = 4;
    if (const JVal* dv = v.Get("dispOffset")) {
        uint32_t tmp = 0;
        if (!ParseU32(*dv, tmp) || tmp >= 32) return false;
        out.spec.dispOffset = static_cast<uint8_t>(tmp);
    }
    if (const JVal* dsv = v.Get("dispSize")) {
        uint32_t tmp = 0;
        if (!ParseU32(*dsv, tmp) || (tmp != 1 && tmp != 4)) return false;
        out.spec.dispSize = static_cast<uint8_t>(tmp);
    }
    if (const JVal* ilv = v.Get("insnLen")) {
        uint32_t tmp = 0;
        if (!ParseU32(*ilv, tmp) || tmp > 32) return false;
        out.spec.insnLen = static_cast<uint8_t>(tmp);
    }
    if (const JVal* edv = v.Get("expectedDisp")) {
        if (!ParseI32(*edv, out.spec.expectedDisp)) return false;
    }
    if (const JVal* etv = v.Get("expectedTargetRva")) {
        if (!ParseU32(*etv, out.spec.expectedTargetRva)) return false;
    }
    if (const JVal* oc = v.Get("offsetCheck"); oc && oc->IsObject()) {
        if (const JVal* io = oc->Get("insOffset")) {
            uint32_t tmp = 0;
            if (!ParseU32(*io, tmp) || tmp >= 32) return false;
            out.spec.dispOffset = static_cast<uint8_t>(tmp);
        }
        if (const JVal* ed = oc->Get("expectedDisp")) {
            if (!ParseI32(*ed, out.spec.expectedDisp)) return false;
        }
        if (const JVal* ds = oc->Get("dispSize")) {
            uint32_t tmp = 0;
            if (!ParseU32(*ds, tmp) || (tmp != 1 && tmp != 4)) return false;
            out.spec.dispSize = static_cast<uint8_t>(tmp);
        }
    }

    if (out.spec.kind == CspProfileV2::GuardKind::OffsetInsn) {
        if (static_cast<size_t>(out.spec.dispOffset) + out.spec.dispSize > out.spec.len) return false;
    } else if (out.spec.kind == CspProfileV2::GuardKind::CallSite ||
               out.spec.kind == CspProfileV2::GuardKind::DataRef) {
        if (static_cast<size_t>(out.spec.dispOffset) + 4 > out.spec.len || out.spec.expectedTargetRva == 0) return false;
    }
    return true;
}

bool SehMemcpy(uintptr_t addr, void* out, size_t len) noexcept {
    if (!addr || !out || !len || addr > UINTPTR_MAX - len) return false;
    __try {
        std::memcpy(out, reinterpret_cast<const void*>(addr), len);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

bool ReadFileUtf8(const std::wstring& path, std::string& out) {
    out.clear();
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(file, &sz) || sz.QuadPart <= 0 || sz.QuadPart > 16 * 1024 * 1024) {
        CloseHandle(file);
        return false;
    }
    out.resize(static_cast<size_t>(sz.QuadPart));
    size_t total = 0;
    while (total < out.size()) {
        DWORD got = 0;
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(out.size() - total, 1u << 20));
        if (!ReadFile(file, out.data() + total, chunk, &got, nullptr) || !got) {
            CloseHandle(file);
            out.clear();
            return false;
        }
        total += got;
    }
    CloseHandle(file);
    if (out.size() >= 3 &&
        static_cast<unsigned char>(out[0]) == 0xEFu &&
        static_cast<unsigned char>(out[1]) == 0xBBu &&
        static_cast<unsigned char>(out[2]) == 0xBFu) {
        out.erase(0, 3);
    }
    return true;
}

bool FileExistsW(const std::wstring& path) noexcept {
    if (path.empty()) return false;
    const DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

bool GetFileSizeBytesW(const std::wstring& path, uint64_t& outSize) noexcept {
    outSize = 0;
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) return false;
    outSize = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | static_cast<uint64_t>(fad.nFileSizeLow);
    return true;
}

int SourceTieBreakRank(CspProfileV2::ProfileSource s) noexcept {
    switch (s) {
    case CspProfileV2::ProfileSource::AppDataJson: return 3;
    case CspProfileV2::ProfileSource::InstallJson: return 2;
    case CspProfileV2::ProfileSource::Builtin:     return 1;
    case CspProfileV2::ProfileSource::ScanCache:   return 0;
    default:                                       return -1;
    }
}

bool ParseStrictJsonU64(const JVal& v, uint64_t& out) noexcept {
    if (v.type == JVal::Type::UInt) { out = v.u; return true; }
    if (v.type == JVal::Type::Int && v.i >= 0) { out = static_cast<uint64_t>(v.i); return true; }
    return false;
}

bool ParseStrictJsonU32(const JVal& v, uint32_t& out) noexcept {
    uint64_t tmp = 0;
    if (!ParseStrictJsonU64(v, tmp) || tmp > 0xFFFFFFFFull) return false;
    out = static_cast<uint32_t>(tmp);
    return true;
}

bool BindTypedRvas(BrushLabRuntimeProfile& p, std::string* outError) {
    auto req = [&](const char* key, uint32_t& dst) -> bool {
        const auto it = p.allRvas.find(key);
        if (it == p.allRvas.end() || it->second == 0) {
            if (outError) *outError = std::string("missing required RVA: ") + key;
            return false;
        }
        dst = it->second;
        return true;
    };

    // IAT (27)
    if (!req("Iat.DispatchMessageW", p.iat.DispatchMessageW) ||
        !req("Iat.BeginPaint", p.iat.BeginPaint) ||
        !req("Iat.EndPaint", p.iat.EndPaint) ||
        !req("Iat.GetPropW", p.iat.GetPropW) ||
        !req("Iat.InvalidateRect", p.iat.InvalidateRect) ||
        !req("Iat.UpdateWindow", p.iat.UpdateWindow) ||
        !req("Iat.SetCursor", p.iat.SetCursor) ||
        !req("Iat.GetUpdateRect", p.iat.GetUpdateRect) ||
        !req("Iat.GetUpdateRgn", p.iat.GetUpdateRgn) ||
        !req("Iat.DefWindowProcW", p.iat.DefWindowProcW) ||
        !req("Iat.SendMessageTimeoutW", p.iat.SendMessageTimeoutW) ||
        !req("Iat.GetMessageW", p.iat.GetMessageW) ||
        !req("Iat.SendNotifyMessageW", p.iat.SendNotifyMessageW) ||
        !req("Iat.SendMessageW", p.iat.SendMessageW) ||
        !req("Iat.PeekMessageW", p.iat.PeekMessageW) ||
        !req("Iat.CallWindowProcW", p.iat.CallWindowProcW) ||
        !req("Iat.DestroyWindow", p.iat.DestroyWindow) ||
        !req("Iat.ShowWindow", p.iat.ShowWindow) ||
        !req("Iat.MoveWindow", p.iat.MoveWindow) ||
        !req("Iat.SetWindowPos", p.iat.SetWindowPos) ||
        !req("Iat.SetParent", p.iat.SetParent) ||
        !req("Iat.WaitForSingleObject", p.iat.WaitForSingleObject) ||
        !req("Iat.WaitForSingleObjectEx", p.iat.WaitForSingleObjectEx) ||
        !req("Iat.Sleep", p.iat.Sleep) ||
        !req("Iat.MsgWaitForMultipleObjects", p.iat.MsgWaitForMultipleObjects) ||
        !req("Iat.MessageBoxW", p.iat.MessageBoxW) ||
        !req("Iat.DoDragDrop", p.iat.DoDragDrop)) return false;

    // VRAM (21)
    if (!req("Vram.PinForRead", p.vram.PinForRead) ||
        !req("Vram.PinForWrite", p.vram.PinForWrite) ||
        !req("Vram.TileRecordCopyFrom", p.vram.TileRecordCopyFrom) ||
        !req("Vram.TileRecordMoveFrom", p.vram.TileRecordMoveFrom) ||
        !req("Vram.BlockCompress", p.vram.BlockCompress) ||
        !req("Vram.BlockEvictRaw", p.vram.BlockEvictRaw) ||
        !req("Vram.BlockBgCompress", p.vram.BlockBgCompress) ||
        !req("Vram.TileRecordDtor", p.vram.TileRecordDtor) ||
        !req("Vram.TileRecordCompactOrFree", p.vram.TileRecordCompactOrFree) ||
        !req("Vram.TileRecordClear", p.vram.TileRecordClear) ||
        !req("Vram.TileRecordResetBlock", p.vram.TileRecordResetBlock) ||
        !req("Vram.BlockSerialize", p.vram.BlockSerialize) ||
        !req("Vram.StrokeFlushFinish", p.vram.StrokeFlushFinish) ||
        !req("Vram.RenderDab", p.vram.RenderDab) ||
        !req("Vram.HookAxis", p.vram.HookAxis) ||
        !req("Vram.HookQuad", p.vram.HookQuad) ||
        !req("Vram.BlockUnpin", p.vram.BlockUnpin) ||
        !req("Vram.ReaderConstruct", p.vram.ReaderConstruct) ||
        !req("Vram.ReaderBegin", p.vram.ReaderBegin) ||
        !req("Vram.ReaderSeek", p.vram.ReaderSeek) ||
        !req("Vram.ReaderDestroy", p.vram.ReaderDestroy)) return false;

    // Tip (16)
    if (!req("Tip.Draw", p.tip.Draw) ||
        !req("Tip.Generate", p.tip.Generate) ||
        !req("Tip.Blit", p.tip.Blit) ||
        !req("Tip.BlendScanline", p.tip.BlendScanline) ||
        !req("Tip.InvalidateView", p.tip.InvalidateView) ||
        !req("Tip.Update", p.tip.Update) ||
        !req("Tip.DrawCallerFunc", p.tip.DrawCallerFunc) ||
        !req("Tip.BlitCallerReturn", p.tip.BlitCallerReturn) ||
        !req("Tip.DrawCallerReturn", p.tip.DrawCallerReturn) ||
        !req("Tip.CallOldRect", p.tip.CallOldRect) ||
        !req("Tip.ReturnOldRect", p.tip.ReturnOldRect) ||
        !req("Tip.CallNewRect", p.tip.CallNewRect) ||
        !req("Tip.ReturnNewRect", p.tip.ReturnNewRect) ||
        !req("Tip.SelfVtable", p.tip.SelfVtable) ||
        !req("Tip.DcVtable", p.tip.DcVtable) ||
        !req("Tip.ImageVtable", p.tip.ImageVtable)) return false;

    // Paint (15)
    if (!req("Paint.Root", p.paint.Root) ||
        !req("Paint.Content", p.paint.Content) ||
        !req("Paint.Present", p.paint.Present) ||
        !req("Paint.Dispatch", p.paint.Dispatch) ||
        !req("Paint.InvalidateWrapper", p.paint.InvalidateWrapper) ||
        !req("Paint.ContentCallerA", p.paint.ContentCallerA) ||
        !req("Paint.ContentCallerB", p.paint.ContentCallerB) ||
        !req("Paint.PresentCaller", p.paint.PresentCaller) ||
        !req("Paint.InvalidateWrapperReturn", p.paint.InvalidateWrapperReturn) ||
        !req("Paint.InvalidateDirtyReturn", p.paint.InvalidateDirtyReturn) ||
        !req("Paint.InvalidateFullReturn", p.paint.InvalidateFullReturn) ||
        !req("Paint.MouseDefaultEventCaller", p.paint.MouseDefaultEventCaller) ||
        !req("Paint.WindowVtable", p.paint.WindowVtable) ||
        !req("Paint.StrokePreviewVtable", p.paint.StrokePreviewVtable) ||
        !req("Paint.StrokePreviewCOL", p.paint.StrokePreviewCOL)) return false;

    // Stroke (5)
    if (!req("Stroke.Vtable", p.stroke.Vtable) ||
        !req("Stroke.Consume", p.stroke.Consume) ||
        !req("Stroke.Initialize", p.stroke.Initialize) ||
        !req("Stroke.ReleaseResources", p.stroke.ReleaseResources) ||
        !req("Stroke.Destructor", p.stroke.Destructor)) return false;

    // Document (37)
    if (!req("Document.SharedCopy", p.document.SharedCopy) ||
        !req("Document.ReleaseControl", p.document.ReleaseControl) ||
        !req("Document.WeakLock", p.document.WeakLock) ||
        !req("Document.PWViewTypeDescriptor", p.document.PWViewTypeDescriptor) ||
        !req("Document.WeakCanvasHolderTypeDescriptor", p.document.WeakCanvasHolderTypeDescriptor) ||
        !req("Document.WeakCanvasHolderVtable", p.document.WeakCanvasHolderVtable) ||
        !req("Document.SashVtable", p.document.SashVtable) ||
        !req("Document.WorkContainerVtable", p.document.WorkContainerVtable) ||
        !req("Document.WorkTabBarVtable", p.document.WorkTabBarVtable) ||
        !req("Document.WorkTabVtable", p.document.WorkTabVtable) ||
        !req("Document.ScrollViewVtable", p.document.ScrollViewVtable) ||
        !req("Document.CanvasViewVtable", p.document.CanvasViewVtable) ||
        !req("Document.CanvasOpenGLVtable", p.document.CanvasOpenGLVtable) ||
        !req("Document.CanvasVtable", p.document.CanvasVtable) ||
        !req("Document.ProjectVtable", p.document.ProjectVtable) ||
        !req("Document.LayerVtable", p.document.LayerVtable) ||
        !req("Document.UXAdaptorVtable", p.document.UXAdaptorVtable) ||
        !req("Document.UXRootVtable", p.document.UXRootVtable) ||
        !req("Document.SurfaceVtable", p.document.SurfaceVtable) ||
        !req("Document.VaultVtable", p.document.VaultVtable) ||
        !req("Document.CloseButtonVtable", p.document.CloseButtonVtable) ||
        !req("Document.ViewInfoHolderVtable", p.document.ViewInfoHolderVtable) ||
        !req("Document.TabKeyHolderVtable", p.document.TabKeyHolderVtable) ||
        !req("Document.LayerManagerVtable", p.document.LayerManagerVtable) ||
        !req("Document.KeyboardVtable", p.document.KeyboardVtable) ||
        !req("Document.ActiveModelVtable", p.document.ActiveModelVtable) ||
        !req("Document.PropertyTableVtable", p.document.PropertyTableVtable) ||
        !req("Document.PropertyTableFunc1", p.document.PropertyTableFunc1) ||
        !req("Document.PropertyTableFunc2", p.document.PropertyTableFunc2) ||
        !req("Document.ViewSlot288Func", p.document.ViewSlot288Func) ||
        !req("Document.RootGlobal", p.document.RootGlobal) ||
        !req("Document.TabKeyGlobal", p.document.TabKeyGlobal) ||
        !req("Document.InstanceGlobal", p.document.InstanceGlobal) ||
        !req("Document.FactoryGlobal", p.document.FactoryGlobal) ||
        !req("Document.ViewInfoKeyValue", p.document.ViewInfoKeyValue) ||
        !req("Document.RegistryCb0", p.document.RegistryCb0) ||
        !req("Document.RegistryCb1", p.document.RegistryCb1)) return false;

    // Brush (5)
    if (!req("Brush.SampleTip", p.brush.SampleTip) ||
        !req("Brush.FillRow", p.brush.FillRow) ||
        !req("Brush.RenderDab", p.brush.RenderDab) ||
        !req("Brush.AxisCallerReturn", p.brush.AxisCallerReturn) ||
        !req("Brush.QuadCallerReturn", p.brush.QuadCallerReturn)) return false;

    // Route (9)
    if (!req("Route.PaintPropertyString", p.route.PaintPropertyString) ||
        !req("Route.HookWindow", p.route.HookWindow) ||
        !req("Route.HookEvent", p.route.HookEvent) ||
        !req("Route.HookDab", p.route.HookDab) ||
        !req("Route.HookFilter", p.route.HookFilter) ||
        !req("Route.HookQuad", p.route.HookQuad) ||
        !req("Route.HookAxis", p.route.HookAxis) ||
        !req("Route.HookRow", p.route.HookRow) ||
        !req("Route.HookCursor", p.route.HookCursor)) return false;

    // Preview (4)
    if (!req("Preview.PropConfigureReturn", p.preview.PropConfigureReturn) ||
        !req("Preview.PropEnqueueReturn", p.preview.PropEnqueueReturn) ||
        !req("Preview.SubtoolConfigureReturn", p.preview.SubtoolConfigureReturn) ||
        !req("Preview.SubtoolEnqueueReturn", p.preview.SubtoolEnqueueReturn)) return false;

    // Queue (13)
    if (!req("Queue.Enqueue", p.queue.Enqueue) ||
        !req("Queue.Start", p.queue.Start) ||
        !req("Queue.Cancel", p.queue.Cancel) ||
        !req("Queue.Sync", p.queue.Sync) ||
        !req("Queue.Reset", p.queue.Reset) ||
        !req("Queue.CallerFunc", p.queue.CallerFunc) ||
        !req("Queue.EnqueueReturn", p.queue.EnqueueReturn) ||
        !req("Queue.StartReturn", p.queue.StartReturn) ||
        !req("Queue.CancelReturn", p.queue.CancelReturn) ||
        !req("Queue.StartContReturn", p.queue.StartContReturn) ||
        !req("Queue.StartAltReturn", p.queue.StartAltReturn) ||
        !req("Queue.ManagerVtable", p.queue.ManagerVtable) ||
        !req("Queue.ManagerCOL", p.queue.ManagerCOL)) return false;

    // Cost (10)
    if (!req("Cost.Controller", p.cost.Controller) ||
        !req("Cost.Subtool", p.cost.Subtool) ||
        !req("Cost.Configure", p.cost.Configure) ||
        !req("Cost.Prepare", p.cost.Prepare) ||
        !req("Cost.Job", p.cost.Job) ||
        !req("Cost.Worker", p.cost.Worker) ||
        !req("Cost.Complete", p.cost.Complete) ||
        !req("Cost.Alternate", p.cost.Alternate) ||
        !req("Cost.Notify", p.cost.Notify) ||
        !req("Cost.Copy", p.cost.Copy)) return false;

    // Generator (4)
    if (!req("Generator.Entry", p.generator.Entry) ||
        !req("Generator.Helper", p.generator.Helper) ||
        !req("Generator.ScaleReturn", p.generator.ScaleReturn) ||
        !req("Generator.GenerateReturn", p.generator.GenerateReturn)) return false;

    // Cancel (7)
    if (!req("Cancel.Process", p.cancel.Process) ||
        !req("Cancel.HostVtable", p.cancel.HostVtable) ||
        !req("Cancel.HostCOL", p.cancel.HostCOL) ||
        !req("Cancel.OperationVtable", p.cancel.OperationVtable) ||
        !req("Cancel.OperationCOL", p.cancel.OperationCOL) ||
        !req("Cancel.ControlVtable", p.cancel.ControlVtable) ||
        !req("Cancel.ControlCOL", p.cancel.ControlCOL)) return false;

    // Tool (6)
    if (!req("Tool.AppHostGlobal", p.tool.AppHostGlobal) ||
        !req("Tool.URApplicationVtable", p.tool.URApplicationVtable) ||
        !req("Tool.ToolManagerVtable", p.tool.ToolManagerVtable) ||
        !req("Tool.BrushToolVtable", p.tool.BrushToolVtable) ||
        !req("Tool.BrushTrackingToolVtable", p.tool.BrushTrackingToolVtable) ||
        !req("Tool.CopyStampToolVtable", p.tool.CopyStampToolVtable)) return false;

    // Stylus (5)
    if (!req("Stylus.TabletPCOnPointer", p.stylus.TabletPCOnPointer) ||
        !req("Stylus.TabletPCConvertPenInfo", p.stylus.TabletPCConvertPenInfo) ||
        !req("Stylus.WintabOnMessage", p.stylus.WintabOnMessage) ||
        !req("Stylus.GetTabletManager", p.stylus.GetTabletManager) ||
        !req("Stylus.DispatchPenEvent", p.stylus.DispatchPenEvent)) return false;

    return true;
}

bool RanksHigher(const BrushLabRuntimeProfile& cand, bool candIsFragment,
                 const BrushLabRuntimeProfile& best, bool bestIsFragment,
                 bool allowDevOverride) noexcept {
    const bool candForce = allowDevOverride && cand.forceOverride;
    const bool bestForce = allowDevOverride && best.forceOverride;
    if (candForce != bestForce) return candForce;
    if (candForce && bestForce) {
        const int candSrc = SourceTieBreakRank(cand.source);
        const int bestSrc = SourceTieBreakRank(best.source);
        if (candSrc != bestSrc) return candSrc > bestSrc;
        if (cand.profileRevision != best.profileRevision) return cand.profileRevision > best.profileRevision;
        if (candIsFragment != bestIsFragment) return !candIsFragment;
        return false;
    }
    if (cand.profileRevision != best.profileRevision) return cand.profileRevision > best.profileRevision;
    const int candSrc = SourceTieBreakRank(cand.source);
    const int bestSrc = SourceTieBreakRank(best.source);
    if (candSrc != bestSrc) return candSrc > bestSrc;
    // Merged <sha>.json wins tie over standalone <sha>.brushLab.json at same source+revision
    if (candIsFragment != bestIsFragment) return !candIsFragment;
    return false;
}

// ============================================================================
// Process-Wide Runtime State
// ============================================================================
struct RuntimeState {
    std::mutex mu;
    bool attempted = false;
    uintptr_t initializedBase = 0;
    std::atomic<bool> ready{false};
    std::atomic<CspProfileV2::ModuleStatus> status{CspProfileV2::ModuleStatus::Uninitialized};
    BrushLabRuntimeProfile activeProfile = MakeBuiltin515Profile();
    std::atomic<const BrushLabRuntimeProfile*> activePtr{nullptr};
    ProfileResolutionDecision lastDecision{};
    std::string lastError;
};

RuntimeState& State() {
    static RuntimeState s;
    if (!s.activePtr.load(std::memory_order_acquire)) {
        const BrushLabRuntimeProfile* expected = nullptr;
        s.activePtr.compare_exchange_strong(expected, &s.activeProfile, std::memory_order_acq_rel);
    }
    return s;
}

std::wstring GetHostExePath() {
    constexpr DWORD kMax = 32768;
    std::wstring path(kMax, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, path.data(), kMax);
    if (!n || n >= kMax) return {};
    path.resize(n);
    return path;
}

std::wstring GetEnvVarW(const wchar_t* name) {
    const DWORD need = GetEnvironmentVariableW(name, nullptr, 0);
    if (!need || need > 32768) return {};
    std::wstring out(need, L'\0');
    const DWORD got = GetEnvironmentVariableW(name, out.data(), need);
    if (!got || got >= need) return {};
    out.resize(got);
    return out;
}

std::wstring GetDefaultAppDataCspPlusDir() {
    const std::wstring localApp = GetEnvVarW(L"LOCALAPPDATA");
    if (localApp.empty()) return {};
    return localApp + L"\\CSPPlus";
}

std::wstring GetInstallProfilesDirFromExe(const std::wstring& exePath) {
    const size_t slash = exePath.rfind(L'\\');
    if (slash == std::wstring::npos) return {};
    return exePath.substr(0, slash) + L"\\profiles";
}

bool VerifyGuardListBySymbols(
    uintptr_t hostBase,
    const BrushLabRuntimeProfile& p,
    const char* const* symbols,
    size_t count,
    const MemReaderFn& reader) noexcept {
    if (!hostBase || !p.verified || p.guards.empty()) return false;
    for (size_t i = 0; i < count; ++i) {
        bool matchedAny = false;
        for (const auto& g : p.guards) {
            if (g.symbol == symbols[i]) {
                matchedAny = true;
                if (!VerifyGuard(hostBase, g, reader)) return false;
            }
        }
        if (!matchedAny) return false;
    }
    return true;
}

} // namespace

// ============================================================================
// Dynamic CSPPlusCore.dll / legacy CSPMODVP.dll C ABI Queries (ZERO Static PE Import)
// ============================================================================
const CspProfileV2::HostProfileV2View* QuerySharedView() noexcept {
    using GetFn = const CspProfileV2::HostProfileV2View* (*)();
    HMODULE vp = BrushLabCoreResolve::ResolveCompanionModule();
    if (!vp) return nullptr;
    auto fn = reinterpret_cast<GetFn>(reinterpret_cast<void*>(GetProcAddress(vp, "CSPPlus_GetHostProfileV2")));
    if (!fn) return nullptr;
    const auto* view = fn();
    if (!view || view->structSize < sizeof(CspProfileV2::HostProfileV2View) ||
        view->abiVersion != CspProfileV2::kPluginAbiVersion || !view->stageAReady) {
        return nullptr;
    }
    return view;
}

bool IsStageBlockedBySafeMode(const char* stageName, uint32_t tier) noexcept {
    if (!stageName || !*stageName) return false;
    using Fn = bool (*)(const char*, uint32_t);
    HMODULE vp = BrushLabCoreResolve::ResolveCompanionModule();
    if (!vp) return false;
    auto fn = reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(vp, "CSPPlus_IsStageBlockedBySafeMode")));
    if (fn) return fn(stageName, tier);
    const auto* view = QuerySharedView();
    return view && view->safeModeActive != 0;
}

void NotifyStageEnter(const char* stageName) noexcept {
    if (!stageName || !*stageName) return;
    using Fn = void (*)(const char*);
    HMODULE vp = BrushLabCoreResolve::ResolveCompanionModule();
    if (!vp) return;
    auto fn = reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(vp, "CSPPlus_NotifyStageEnter")));
    if (fn) fn(stageName);
}

// ============================================================================
// Pure Utility & Parsing Functions
// ============================================================================
bool ParseSha256Hex(const std::string& hex, std::array<uint8_t, 32>& outBytes) noexcept {
    if (hex.size() != 64) return false;
    for (size_t i = 0; i < 32; ++i) {
        uint8_t hi = 0, lo = 0;
        if (!ParseHexNibble(hex[i * 2], hi) || !ParseHexNibble(hex[i * 2 + 1], lo)) return false;
        outBytes[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return true;
}

bool ComputeFileSha256Hex(const wchar_t* path, std::string& outHex, std::array<uint8_t, 32>* outBytes) noexcept {
    outHex.clear();
    if (!path || !*path) return false;
    HANDLE file = CreateFileW(path, GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;

    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    bool ok = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0;
    if (ok) ok = BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) >= 0;

    std::vector<uint8_t> buf;
    try { buf.resize(65536); } catch (...) { ok = false; }
    DWORD got = 0;
    while (ok) {
        if (!ReadFile(file, buf.data(), static_cast<DWORD>(buf.size()), &got, nullptr)) { ok = false; break; }
        if (!got) break;
        ok = BCryptHashData(hash, buf.data(), got, 0) >= 0;
    }
    std::array<uint8_t, 32> digest{};
    if (ok) ok = BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) >= 0;
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(file);
    if (!ok) return false;

    static constexpr char kHex[] = "0123456789abcdef";
    char hex[65]{};
    for (size_t i = 0; i < 32; ++i) {
        hex[i * 2] = kHex[digest[i] >> 4];
        hex[i * 2 + 1] = kHex[digest[i] & 0x0Fu];
    }
    try { outHex.assign(hex, 64); } catch (...) { return false; }
    if (outBytes) *outBytes = digest;
    return true;
}

bool ParsePatternString(const std::string& pat, uint8_t bytes[32], uint8_t mask[32], uint8_t& len) noexcept {
    std::memset(bytes, 0, 32);
    std::memset(mask, 0, 32);
    len = 0;
    size_t i = 0;
    const size_t n = pat.size();
    while (i < n) {
        while (i < n && (pat[i] == ' ' || pat[i] == '\t' || pat[i] == ',')) ++i;
        if (i >= n) break;
        if (len >= 32) return false;
        if (pat[i] == '?') {
            if (i + 1 < n && pat[i + 1] == '?') i += 2;
            else ++i;
            if (i < n && pat[i] != ' ' && pat[i] != '\t' && pat[i] != ',') return false;
            bytes[len] = 0;
            mask[len] = 0;
            ++len;
        } else {
            if (i + 1 >= n) return false;
            uint8_t hi = 0, lo = 0;
            if (!ParseHexNibble(pat[i], hi) || !ParseHexNibble(pat[i + 1], lo)) return false;
            i += 2;
            if (i < n && pat[i] != ' ' && pat[i] != '\t' && pat[i] != ',') return false;
            bytes[len] = static_cast<uint8_t>((hi << 4) | lo);
            mask[len] = 0xFFu;
            ++len;
        }
    }
    return len > 0;
}

BrushLabRuntimeProfile MakeBuiltin515Profile() {
    BrushLabRuntimeProfile p{};
    p.source = CspProfileV2::ProfileSource::Builtin;
    p.hostFamily = CspProfileV2::HostFamily::CspEx;
    p.schemaVersion = CspProfileV2::kSchemaVersion;
    p.profileRevision = 1;
    p.minPluginAbi = CspProfileV2::kPluginAbiVersion;
    p.maxPluginAbi = CspProfileV2::kPluginAbiVersion;
    p.verified = true;
    p.hostSha256 = BrushHostProfile::HostSha256;
    p.hostSha256Bytes = BrushHostProfile::HostSha256Bytes;
    p.hostVersion = "5.1.5.0";
    p.hostDisplayName = "CLIP STUDIO PAINT 5.1.5 (builtin)";
    p.trustState = CspProfileV2::ProfileTrustState::CompiledBuiltin;
    p.purpose = CspProfileV2::ProfilePurpose::ProductionOfficial;
    p.codeHashState = CspProfileV2::ProfileCodeHashState::NotConfigured;
    p.allowedModuleScopeMask = CspProfileV2::kProfileScopeAllOfficial;
    p.trustNote = "builtin_compiled";

    p.imageSize = BrushHostProfile::ImageSize;
    p.timeDateStamp = BrushHostProfile::TimeDateStamp;
    p.textBegin = static_cast<uint32_t>(BrushHostProfile::TextBegin);
    p.textEnd = static_cast<uint32_t>(BrushHostProfile::TextEnd);
    p.textVirtualEnd = static_cast<uint32_t>(BrushHostProfile::TextVirtualEnd);
    p.rdataBegin = static_cast<uint32_t>(BrushHostProfile::RdataBegin);
    p.rdataEnd = static_cast<uint32_t>(BrushHostProfile::RdataEnd);

    auto add = [&](const char* k, uint32_t v, uint32_t& dst) {
        dst = v;
        p.allRvas[k] = v;
    };

    // IAT (27)
    add("Iat.DispatchMessageW", BrushHostProfile::Iat::Slot_DispatchMessageW, p.iat.DispatchMessageW);
    add("Iat.BeginPaint", BrushHostProfile::Iat::Slot_BeginPaint, p.iat.BeginPaint);
    add("Iat.EndPaint", BrushHostProfile::Iat::Slot_EndPaint, p.iat.EndPaint);
    add("Iat.GetPropW", BrushHostProfile::Iat::Slot_GetPropW, p.iat.GetPropW);
    add("Iat.InvalidateRect", BrushHostProfile::Iat::Slot_InvalidateRect, p.iat.InvalidateRect);
    add("Iat.UpdateWindow", BrushHostProfile::Iat::Slot_UpdateWindow, p.iat.UpdateWindow);
    add("Iat.SetCursor", BrushHostProfile::Iat::Slot_SetCursor, p.iat.SetCursor);
    add("Iat.GetUpdateRect", BrushHostProfile::Iat::Slot_GetUpdateRect, p.iat.GetUpdateRect);
    add("Iat.GetUpdateRgn", BrushHostProfile::Iat::Slot_GetUpdateRgn, p.iat.GetUpdateRgn);
    add("Iat.DefWindowProcW", BrushHostProfile::Iat::Slot_DefWindowProcW, p.iat.DefWindowProcW);
    add("Iat.SendMessageTimeoutW", BrushHostProfile::Iat::Slot_SendMessageTimeoutW, p.iat.SendMessageTimeoutW);
    add("Iat.GetMessageW", BrushHostProfile::Iat::Slot_GetMessageW, p.iat.GetMessageW);
    add("Iat.SendNotifyMessageW", BrushHostProfile::Iat::Slot_SendNotifyMessageW, p.iat.SendNotifyMessageW);
    add("Iat.SendMessageW", BrushHostProfile::Iat::Slot_SendMessageW, p.iat.SendMessageW);
    add("Iat.PeekMessageW", BrushHostProfile::Iat::Slot_PeekMessageW, p.iat.PeekMessageW);
    add("Iat.CallWindowProcW", BrushHostProfile::Iat::Slot_CallWindowProcW, p.iat.CallWindowProcW);
    add("Iat.DestroyWindow", BrushHostProfile::Iat::Slot_DestroyWindow, p.iat.DestroyWindow);
    add("Iat.ShowWindow", BrushHostProfile::Iat::Slot_ShowWindow, p.iat.ShowWindow);
    add("Iat.MoveWindow", BrushHostProfile::Iat::Slot_MoveWindow, p.iat.MoveWindow);
    add("Iat.SetWindowPos", BrushHostProfile::Iat::Slot_SetWindowPos, p.iat.SetWindowPos);
    add("Iat.SetParent", BrushHostProfile::Iat::Slot_SetParent, p.iat.SetParent);
    add("Iat.WaitForSingleObject", BrushHostProfile::Iat::Slot_WaitForSingleObject, p.iat.WaitForSingleObject);
    add("Iat.WaitForSingleObjectEx", BrushHostProfile::Iat::Slot_WaitForSingleObjectEx, p.iat.WaitForSingleObjectEx);
    add("Iat.Sleep", BrushHostProfile::Iat::Slot_Sleep, p.iat.Sleep);
    add("Iat.MsgWaitForMultipleObjects", BrushHostProfile::Iat::Slot_MsgWaitForMultipleObjects, p.iat.MsgWaitForMultipleObjects);
    add("Iat.MessageBoxW", BrushHostProfile::Iat::Slot_MessageBoxW, p.iat.MessageBoxW);
    add("Iat.DoDragDrop", BrushHostProfile::Iat::Slot_DoDragDrop, p.iat.DoDragDrop);

    // VRAM (21)
    add("Vram.PinForRead", BrushHostProfile::Vram::PinForRead, p.vram.PinForRead);
    add("Vram.PinForWrite", BrushHostProfile::Vram::PinForWrite, p.vram.PinForWrite);
    add("Vram.TileRecordCopyFrom", BrushHostProfile::Vram::TileRecordCopyFrom, p.vram.TileRecordCopyFrom);
    add("Vram.TileRecordMoveFrom", BrushHostProfile::Vram::TileRecordMoveFrom, p.vram.TileRecordMoveFrom);
    add("Vram.BlockCompress", BrushHostProfile::Vram::BlockCompress, p.vram.BlockCompress);
    add("Vram.BlockEvictRaw", BrushHostProfile::Vram::BlockEvictRaw, p.vram.BlockEvictRaw);
    add("Vram.BlockBgCompress", BrushHostProfile::Vram::BlockBgCompress, p.vram.BlockBgCompress);
    add("Vram.TileRecordDtor", BrushHostProfile::Vram::TileRecordDtor, p.vram.TileRecordDtor);
    add("Vram.TileRecordCompactOrFree", BrushHostProfile::Vram::TileRecordCompactOrFree, p.vram.TileRecordCompactOrFree);
    add("Vram.TileRecordClear", BrushHostProfile::Vram::TileRecordClear, p.vram.TileRecordClear);
    add("Vram.TileRecordResetBlock", BrushHostProfile::Vram::TileRecordResetBlock, p.vram.TileRecordResetBlock);
    add("Vram.BlockSerialize", BrushHostProfile::Vram::BlockSerialize, p.vram.BlockSerialize);
    add("Vram.StrokeFlushFinish", BrushHostProfile::Vram::StrokeFlushFinish, p.vram.StrokeFlushFinish);
    add("Vram.RenderDab", BrushHostProfile::Vram::RenderDab, p.vram.RenderDab);
    add("Vram.HookAxis", BrushHostProfile::Vram::HookAxis, p.vram.HookAxis);
    add("Vram.HookQuad", BrushHostProfile::Vram::HookQuad, p.vram.HookQuad);
    add("Vram.BlockUnpin", BrushHostProfile::Vram::BlockUnpin, p.vram.BlockUnpin);
    add("Vram.ReaderConstruct", BrushHostProfile::Vram::ReaderConstruct, p.vram.ReaderConstruct);
    add("Vram.ReaderBegin", BrushHostProfile::Vram::ReaderBegin, p.vram.ReaderBegin);
    add("Vram.ReaderSeek", BrushHostProfile::Vram::ReaderSeek, p.vram.ReaderSeek);
    add("Vram.ReaderDestroy", BrushHostProfile::Vram::ReaderDestroy, p.vram.ReaderDestroy);

    // Tip (16)
    add("Tip.Draw", BrushHostProfile::Tip::Draw, p.tip.Draw);
    add("Tip.Generate", BrushHostProfile::Tip::Generate, p.tip.Generate);
    add("Tip.Blit", BrushHostProfile::Tip::Blit, p.tip.Blit);
    add("Tip.BlendScanline", BrushHostProfile::Tip::BlendScanline, p.tip.BlendScanline);
    add("Tip.InvalidateView", BrushHostProfile::Tip::InvalidateView, p.tip.InvalidateView);
    add("Tip.Update", BrushHostProfile::Tip::Update, p.tip.Update);
    add("Tip.DrawCallerFunc", BrushHostProfile::Tip::DrawCallerFunc, p.tip.DrawCallerFunc);
    add("Tip.BlitCallerReturn", BrushHostProfile::Tip::BlitCallerReturn, p.tip.BlitCallerReturn);
    add("Tip.DrawCallerReturn", BrushHostProfile::Tip::DrawCallerReturn, p.tip.DrawCallerReturn);
    add("Tip.CallOldRect", BrushHostProfile::Tip::CallOldRect, p.tip.CallOldRect);
    add("Tip.ReturnOldRect", BrushHostProfile::Tip::ReturnOldRect, p.tip.ReturnOldRect);
    add("Tip.CallNewRect", BrushHostProfile::Tip::CallNewRect, p.tip.CallNewRect);
    add("Tip.ReturnNewRect", BrushHostProfile::Tip::ReturnNewRect, p.tip.ReturnNewRect);
    add("Tip.SelfVtable", BrushHostProfile::Tip::SelfVtable, p.tip.SelfVtable);
    add("Tip.DcVtable", BrushHostProfile::Tip::DcVtable, p.tip.DcVtable);
    add("Tip.ImageVtable", BrushHostProfile::Tip::ImageVtable, p.tip.ImageVtable);

    // Paint (15 + 2)
    add("Paint.Root", BrushHostProfile::Paint::Root, p.paint.Root);
    add("Paint.Content", BrushHostProfile::Paint::Content, p.paint.Content);
    add("Paint.Present", BrushHostProfile::Paint::Present, p.paint.Present);
    add("Paint.Dispatch", BrushHostProfile::Paint::Dispatch, p.paint.Dispatch);
    add("Paint.InvalidateWrapper", BrushHostProfile::Paint::InvalidateWrapper, p.paint.InvalidateWrapper);
    add("Paint.ContentCallerA", BrushHostProfile::Paint::ContentCallerA, p.paint.ContentCallerA);
    add("Paint.ContentCallerB", BrushHostProfile::Paint::ContentCallerB, p.paint.ContentCallerB);
    add("Paint.PresentCaller", BrushHostProfile::Paint::PresentCaller, p.paint.PresentCaller);
    add("Paint.InvalidateWrapperReturn", BrushHostProfile::Paint::InvalidateWrapperReturn, p.paint.InvalidateWrapperReturn);
    add("Paint.InvalidateDirtyReturn", BrushHostProfile::Paint::InvalidateDirtyReturn, p.paint.InvalidateDirtyReturn);
    add("Paint.InvalidateFullReturn", BrushHostProfile::Paint::InvalidateFullReturn, p.paint.InvalidateFullReturn);
    add("Paint.MouseDefaultEventCaller", BrushHostProfile::Paint::MouseDefaultEventCaller, p.paint.MouseDefaultEventCaller);
    add("Paint.WindowVtable", BrushHostProfile::Paint::WindowVtable, p.paint.WindowVtable);
    add("Paint.StrokePreviewVtable", BrushHostProfile::Paint::StrokePreviewVtable, p.paint.StrokePreviewVtable);
    add("Paint.StrokePreviewCOL", BrushHostProfile::Paint::StrokePreviewCOL, p.paint.StrokePreviewCOL);
    p.paint.InvalidateCallers = {p.paint.InvalidateDirtyReturn, p.paint.InvalidateFullReturn};

    // Stroke (5)
    add("Stroke.Vtable", BrushHostProfile::Stroke::Vtable, p.stroke.Vtable);
    add("Stroke.Consume", BrushHostProfile::Stroke::Consume, p.stroke.Consume);
    add("Stroke.Initialize", BrushHostProfile::Stroke::Initialize, p.stroke.Initialize);
    add("Stroke.ReleaseResources", BrushHostProfile::Stroke::ReleaseResources, p.stroke.ReleaseResources);
    add("Stroke.Destructor", BrushHostProfile::Stroke::Destructor, p.stroke.Destructor);

    // Document (37)
    add("Document.SharedCopy", BrushHostProfile::Document::SharedCopy, p.document.SharedCopy);
    add("Document.ReleaseControl", BrushHostProfile::Document::ReleaseControl, p.document.ReleaseControl);
    add("Document.WeakLock", BrushHostProfile::Document::WeakLock, p.document.WeakLock);
    add("Document.PWViewTypeDescriptor", BrushHostProfile::Document::PWViewTypeDescriptor, p.document.PWViewTypeDescriptor);
    add("Document.WeakCanvasHolderTypeDescriptor", BrushHostProfile::Document::WeakCanvasHolderTypeDescriptor, p.document.WeakCanvasHolderTypeDescriptor);
    add("Document.WeakCanvasHolderVtable", BrushHostProfile::Document::WeakCanvasHolderVtable, p.document.WeakCanvasHolderVtable);
    add("Document.SashVtable", BrushHostProfile::Document::SashVtable, p.document.SashVtable);
    add("Document.WorkContainerVtable", BrushHostProfile::Document::WorkContainerVtable, p.document.WorkContainerVtable);
    add("Document.WorkTabBarVtable", BrushHostProfile::Document::WorkTabBarVtable, p.document.WorkTabBarVtable);
    add("Document.WorkTabVtable", BrushHostProfile::Document::WorkTabVtable, p.document.WorkTabVtable);
    add("Document.ScrollViewVtable", BrushHostProfile::Document::ScrollViewVtable, p.document.ScrollViewVtable);
    add("Document.CanvasViewVtable", BrushHostProfile::Document::CanvasViewVtable, p.document.CanvasViewVtable);
    add("Document.CanvasOpenGLVtable", BrushHostProfile::Document::CanvasOpenGLVtable, p.document.CanvasOpenGLVtable);
    add("Document.CanvasVtable", BrushHostProfile::Document::CanvasVtable, p.document.CanvasVtable);
    add("Document.ProjectVtable", BrushHostProfile::Document::ProjectVtable, p.document.ProjectVtable);
    add("Document.LayerVtable", BrushHostProfile::Document::LayerVtable, p.document.LayerVtable);
    add("Document.UXAdaptorVtable", BrushHostProfile::Document::UXAdaptorVtable, p.document.UXAdaptorVtable);
    add("Document.UXRootVtable", BrushHostProfile::Document::UXRootVtable, p.document.UXRootVtable);
    add("Document.SurfaceVtable", BrushHostProfile::Document::SurfaceVtable, p.document.SurfaceVtable);
    add("Document.VaultVtable", BrushHostProfile::Document::VaultVtable, p.document.VaultVtable);
    add("Document.CloseButtonVtable", BrushHostProfile::Document::CloseButtonVtable, p.document.CloseButtonVtable);
    add("Document.ViewInfoHolderVtable", BrushHostProfile::Document::ViewInfoHolderVtable, p.document.ViewInfoHolderVtable);
    add("Document.TabKeyHolderVtable", BrushHostProfile::Document::TabKeyHolderVtable, p.document.TabKeyHolderVtable);
    add("Document.LayerManagerVtable", BrushHostProfile::Document::LayerManagerVtable, p.document.LayerManagerVtable);
    add("Document.KeyboardVtable", BrushHostProfile::Document::KeyboardVtable, p.document.KeyboardVtable);
    add("Document.ActiveModelVtable", BrushHostProfile::Document::ActiveModelVtable, p.document.ActiveModelVtable);
    add("Document.PropertyTableVtable", BrushHostProfile::Document::PropertyTableVtable, p.document.PropertyTableVtable);
    add("Document.PropertyTableFunc1", BrushHostProfile::Document::PropertyTableFunc1, p.document.PropertyTableFunc1);
    add("Document.PropertyTableFunc2", BrushHostProfile::Document::PropertyTableFunc2, p.document.PropertyTableFunc2);
    add("Document.ViewSlot288Func", BrushHostProfile::Document::ViewSlot288Func, p.document.ViewSlot288Func);
    add("Document.RootGlobal", BrushHostProfile::Document::RootGlobal, p.document.RootGlobal);
    add("Document.TabKeyGlobal", BrushHostProfile::Document::TabKeyGlobal, p.document.TabKeyGlobal);
    add("Document.InstanceGlobal", BrushHostProfile::Document::InstanceGlobal, p.document.InstanceGlobal);
    add("Document.FactoryGlobal", BrushHostProfile::Document::FactoryGlobal, p.document.FactoryGlobal);
    add("Document.ViewInfoKeyValue", BrushHostProfile::Document::ViewInfoKeyValue, p.document.ViewInfoKeyValue);
    add("Document.RegistryCb0", BrushHostProfile::Document::RegistryCb0, p.document.RegistryCb0);
    add("Document.RegistryCb1", BrushHostProfile::Document::RegistryCb1, p.document.RegistryCb1);

    // Brush (5)
    add("Brush.SampleTip", BrushHostProfile::Brush::SampleTip, p.brush.SampleTip);
    add("Brush.FillRow", BrushHostProfile::Brush::FillRow, p.brush.FillRow);
    add("Brush.RenderDab", BrushHostProfile::Brush::RenderDab, p.brush.RenderDab);
    add("Brush.AxisCallerReturn", BrushHostProfile::Brush::AxisCallerReturn, p.brush.AxisCallerReturn);
    add("Brush.QuadCallerReturn", BrushHostProfile::Brush::QuadCallerReturn, p.brush.QuadCallerReturn);

    // Route (9)
    add("Route.PaintPropertyString", BrushHostProfile::Route::PaintPropertyString, p.route.PaintPropertyString);
    add("Route.HookWindow", BrushHostProfile::Route::HookWindow, p.route.HookWindow);
    add("Route.HookEvent", BrushHostProfile::Route::HookEvent, p.route.HookEvent);
    add("Route.HookDab", BrushHostProfile::Route::HookDab, p.route.HookDab);
    add("Route.HookFilter", BrushHostProfile::Route::HookFilter, p.route.HookFilter);
    add("Route.HookQuad", BrushHostProfile::Route::HookQuad, p.route.HookQuad);
    add("Route.HookAxis", BrushHostProfile::Route::HookAxis, p.route.HookAxis);
    add("Route.HookRow", BrushHostProfile::Route::HookRow, p.route.HookRow);
    add("Route.HookCursor", BrushHostProfile::Route::HookCursor, p.route.HookCursor);

    // Preview (4)
    add("Preview.PropConfigureReturn", BrushHostProfile::Preview::PropConfigureReturn, p.preview.PropConfigureReturn);
    add("Preview.PropEnqueueReturn", BrushHostProfile::Preview::PropEnqueueReturn, p.preview.PropEnqueueReturn);
    add("Preview.SubtoolConfigureReturn", BrushHostProfile::Preview::SubtoolConfigureReturn, p.preview.SubtoolConfigureReturn);
    add("Preview.SubtoolEnqueueReturn", BrushHostProfile::Preview::SubtoolEnqueueReturn, p.preview.SubtoolEnqueueReturn);

    // Queue (13 + 8)
    add("Queue.Enqueue", BrushHostProfile::Queue::Enqueue, p.queue.Enqueue);
    add("Queue.Start", BrushHostProfile::Queue::Start, p.queue.Start);
    add("Queue.Cancel", BrushHostProfile::Queue::Cancel, p.queue.Cancel);
    add("Queue.Sync", BrushHostProfile::Queue::Sync, p.queue.Sync);
    add("Queue.Reset", BrushHostProfile::Queue::Reset, p.queue.Reset);
    add("Queue.CallerFunc", BrushHostProfile::Queue::CallerFunc, p.queue.CallerFunc);
    add("Queue.EnqueueReturn", BrushHostProfile::Queue::EnqueueReturn, p.queue.EnqueueReturn);
    add("Queue.StartReturn", BrushHostProfile::Queue::StartReturn, p.queue.StartReturn);
    add("Queue.CancelReturn", BrushHostProfile::Queue::CancelReturn, p.queue.CancelReturn);
    add("Queue.StartContReturn", BrushHostProfile::Queue::StartContReturn, p.queue.StartContReturn);
    add("Queue.StartAltReturn", BrushHostProfile::Queue::StartAltReturn, p.queue.StartAltReturn);
    add("Queue.ManagerVtable", BrushHostProfile::Queue::ManagerVtable, p.queue.ManagerVtable);
    add("Queue.ManagerCOL", BrushHostProfile::Queue::ManagerCOL, p.queue.ManagerCOL);
    for (size_t i = 0; i < 8; ++i) p.queue.EnqueueReturns[i] = BrushHostProfile::Queue::EnqueueReturns[i];

    // Cost (10)
    add("Cost.Controller", BrushHostProfile::Cost::Controller, p.cost.Controller);
    add("Cost.Subtool", BrushHostProfile::Cost::Subtool, p.cost.Subtool);
    add("Cost.Configure", BrushHostProfile::Cost::Configure, p.cost.Configure);
    add("Cost.Prepare", BrushHostProfile::Cost::Prepare, p.cost.Prepare);
    add("Cost.Job", BrushHostProfile::Cost::Job, p.cost.Job);
    add("Cost.Worker", BrushHostProfile::Cost::Worker, p.cost.Worker);
    add("Cost.Complete", BrushHostProfile::Cost::Complete, p.cost.Complete);
    add("Cost.Alternate", BrushHostProfile::Cost::Alternate, p.cost.Alternate);
    add("Cost.Notify", BrushHostProfile::Cost::Notify, p.cost.Notify);
    add("Cost.Copy", BrushHostProfile::Cost::Copy, p.cost.Copy);

    // Generator (4)
    add("Generator.Entry", BrushHostProfile::Generator::Entry, p.generator.Entry);
    add("Generator.Helper", BrushHostProfile::Generator::Helper, p.generator.Helper);
    add("Generator.ScaleReturn", BrushHostProfile::Generator::ScaleReturn, p.generator.ScaleReturn);
    add("Generator.GenerateReturn", BrushHostProfile::Generator::GenerateReturn, p.generator.GenerateReturn);

    // Cancel (7)
    add("Cancel.Process", BrushHostProfile::Cancel::Process, p.cancel.Process);
    add("Cancel.HostVtable", BrushHostProfile::Cancel::HostVtable, p.cancel.HostVtable);
    add("Cancel.HostCOL", BrushHostProfile::Cancel::HostCOL, p.cancel.HostCOL);
    add("Cancel.OperationVtable", BrushHostProfile::Cancel::OperationVtable, p.cancel.OperationVtable);
    add("Cancel.OperationCOL", BrushHostProfile::Cancel::OperationCOL, p.cancel.OperationCOL);
    add("Cancel.ControlVtable", BrushHostProfile::Cancel::ControlVtable, p.cancel.ControlVtable);
    add("Cancel.ControlCOL", BrushHostProfile::Cancel::ControlCOL, p.cancel.ControlCOL);

    // Tool (6)
    add("Tool.AppHostGlobal", BrushHostProfile::Tool::AppHostGlobal, p.tool.AppHostGlobal);
    add("Tool.URApplicationVtable", BrushHostProfile::Tool::URApplicationVtable, p.tool.URApplicationVtable);
    add("Tool.ToolManagerVtable", BrushHostProfile::Tool::ToolManagerVtable, p.tool.ToolManagerVtable);
    add("Tool.BrushToolVtable", BrushHostProfile::Tool::BrushToolVtable, p.tool.BrushToolVtable);
    add("Tool.BrushTrackingToolVtable", BrushHostProfile::Tool::BrushTrackingToolVtable, p.tool.BrushTrackingToolVtable);
    add("Tool.CopyStampToolVtable", BrushHostProfile::Tool::CopyStampToolVtable, p.tool.CopyStampToolVtable);

    // Stylus (5)
    add("Stylus.TabletPCOnPointer", BrushHostProfile::Stylus::TabletPCOnPointer, p.stylus.TabletPCOnPointer);
    add("Stylus.TabletPCConvertPenInfo", BrushHostProfile::Stylus::TabletPCConvertPenInfo, p.stylus.TabletPCConvertPenInfo);
    add("Stylus.WintabOnMessage", BrushHostProfile::Stylus::WintabOnMessage, p.stylus.WintabOnMessage);
    add("Stylus.GetTabletManager", BrushHostProfile::Stylus::GetTabletManager, p.stylus.GetTabletManager);
    add("Stylus.DispatchPenEvent", BrushHostProfile::Stylus::DispatchPenEvent, p.stylus.DispatchPenEvent);

    // Populate Builtin 5.1.5 VRAM guards (21 prologues) so VerifyAllGuards works uniformly
    static constexpr const char* kVramHookSymbols[14] = {
        "Vram.PinForRead", "Vram.PinForWrite", "Vram.TileRecordCopyFrom", "Vram.TileRecordMoveFrom",
        "Vram.BlockCompress", "Vram.BlockEvictRaw", "Vram.BlockBgCompress", "Vram.TileRecordDtor",
        "Vram.TileRecordCompactOrFree", "Vram.TileRecordClear", "Vram.TileRecordResetBlock",
        "Vram.BlockSerialize", "Vram.StrokeFlushFinish", "Vram.RenderDab",
    };
    static constexpr const char* kVramDirectSymbols[5] = {
        "Vram.BlockUnpin", "Vram.ReaderConstruct", "Vram.ReaderBegin", "Vram.ReaderSeek", "Vram.ReaderDestroy",
    };
    static constexpr const char* kVramChainedSymbols[2] = {
        "Route.HookAxis", "Route.HookQuad",
    };
    auto addVramGuard = [&](const BrushHostProfile::Vram::EntryGuard& eg, const char* sym, bool isWrite, bool chained) {
        BrushGuardEntry e{};
        e.symbol = sym;
        e.isWrite = isWrite;
        e.chained = chained;
        e.spec.rva = static_cast<uint32_t>(eg.rva);
        e.spec.kind = CspProfileV2::GuardKind::Prologue;
        e.spec.len = 16;
        std::memcpy(e.spec.bytes, eg.bytes.data(), 16);
        std::memset(e.spec.mask, 0xFF, 16);
        p.guards.push_back(std::move(e));
    };
    for (size_t i = 0; i < 14; ++i) addVramGuard(BrushHostProfile::Vram::HookGuards[i], kVramHookSymbols[i], true, false);
    for (size_t i = 0; i < 5; ++i)  addVramGuard(BrushHostProfile::Vram::DirectCallGuards[i], kVramDirectSymbols[i], false, false);
    for (size_t i = 0; i < 2; ++i)  addVramGuard(BrushHostProfile::Vram::ChainedHookGuards[i], kVramChainedSymbols[i], true, true);

    return p;
}

bool ParseBrushLabJson(
    const char* rawJson,
    size_t rawLen,
    const std::string& expectedHostSha256,
    CspProfileV2::ProfileSource source,
    const std::string& pathUtf8,
    BrushLabRuntimeProfile& outProfile,
    std::string* outError) {
    outProfile = BrushLabRuntimeProfile{};
    if (!rawJson || !rawLen) {
        if (outError) *outError = "empty JSON";
        return false;
    }
    const std::string wantSha = ToLowerAscii(expectedHostSha256);
    std::array<uint8_t, 32> wantBytes{};
    if (!ParseSha256Hex(wantSha, wantBytes)) {
        if (outError) *outError = "invalid expected SHA-256";
        return false;
    }

    JVal root;
    JsonParser parser(rawJson, rawLen);
    if (!parser.Parse(root) || !root.IsObject()) {
        if (outError) *outError = "JSON parse failed";
        return false;
    }

    uint32_t schemaVer = 0, rev = 0;
    const JVal* sv = root.Get("schemaVersion");
    const JVal* rv = root.Get("profileRevision");
    if (!sv || !ParseU32(*sv, schemaVer) || schemaVer != CspProfileV2::kSchemaVersion) {
        if (outError) *outError = "unsupported schemaVersion";
        return false;
    }
    if (!rv || !ParseU32(*rv, rev) || rev == 0) {
        if (outError) *outError = "invalid profileRevision";
        return false;
    }

    uint32_t minAbi = CspProfileV2::kPluginAbiVersion;
    uint32_t maxAbi = CspProfileV2::kPluginAbiVersion;
    if (const JVal* v = root.Get("minPluginAbi")) {
        if (!ParseU32(*v, minAbi)) { if (outError) *outError = "invalid minPluginAbi"; return false; }
    }
    if (const JVal* v = root.Get("maxPluginAbi")) {
        if (!ParseU32(*v, maxAbi)) { if (outError) *outError = "invalid maxPluginAbi"; return false; }
    }
    if (CspProfileV2::kPluginAbiVersion < minAbi || CspProfileV2::kPluginAbiVersion > maxAbi) {
        if (outError) *outError = "ABI version out of range";
        return false;
    }

    bool forceOverride = false;
    if (const JVal* v = root.Get("forceOverride")) {
        if (!v->IsBool()) { if (outError) *outError = "invalid forceOverride"; return false; }
        forceOverride = v->b;
    }

    const JVal* host = root.Get("host");
    if (!host || !host->IsObject()) {
        if (outError) *outError = "missing host object";
        return false;
    }
    const JVal* shaV = host->Get("sha256");
    if (!shaV || !shaV->IsString()) {
        if (outError) *outError = "missing host.sha256";
        return false;
    }
    const std::string jsonSha = ToLowerAscii(shaV->s);
    if (jsonSha != wantSha) {
        if (outError) *outError = "host.sha256 mismatch";
        return false;
    }

    const JVal* modules = root.Get("modules");
    if (!modules || !modules->IsObject()) {
        if (outError) *outError = "missing modules object";
        return false;
    }
    const JVal* mod = modules->Get("channelA.brushLab");
    if (!mod || !mod->IsObject()) {
        if (outError) *outError = "missing modules['channelA.brushLab']";
        return false;
    }

    outProfile.source = source;
    outProfile.schemaVersion = schemaVer;
    outProfile.profileRevision = rev;
    outProfile.minPluginAbi = minAbi;
    outProfile.maxPluginAbi = maxAbi;
    outProfile.forceOverride = forceOverride;
    outProfile.hostSha256 = jsonSha;
    outProfile.hostSha256Bytes = wantBytes;
    outProfile.profilePathUtf8 = pathUtf8;
    if (const JVal* v = host->Get("version"); v && v->IsString()) outProfile.hostVersion = v->s;
    if (const JVal* v = host->Get("displayName"); v && v->IsString()) outProfile.hostDisplayName = v->s;
    if (const JVal* v = host->Get("family"); v && v->IsString()) outProfile.hostFamily = ParseFamily(v->s);
    if (const JVal* v = host->Get("isPacked"); v && v->IsBool()) outProfile.isPackedHost = v->b;
    if (const JVal* v = host->Get("codeSectionHash"); v && v->IsString()) {
        outProfile.codeSectionHash = ToLowerAscii(v->s);
    }

    const JVal* verV = mod->Get("verified");
    outProfile.verified = (verV && verV->IsBool() && verV->b);

    // Parse rvas (scalars + arrays)
    const JVal* rvas = mod->Get("rvas");
    if (!rvas || !rvas->IsObject()) {
        if (outError) *outError = "missing channelA.brushLab.rvas";
        return false;
    }
    bool haveInvalidateCallers = false;
    bool haveEnqueueReturns = false;
    for (const auto& kv : rvas->obj) {
        if (kv.second.IsArray()) {
            if (kv.first == "Paint.InvalidateCallers") {
                if (kv.second.arr.size() != 2) { if (outError) *outError = "Paint.InvalidateCallers size != 2"; return false; }
                for (size_t i = 0; i < 2; ++i) {
                    if (!ParseU32(kv.second.arr[i], outProfile.paint.InvalidateCallers[i]) ||
                        !outProfile.paint.InvalidateCallers[i]) {
                        if (outError) *outError = "invalid Paint.InvalidateCallers entry";
                        return false;
                    }
                }
                haveInvalidateCallers = true;
            } else if (kv.first == "Queue.EnqueueReturns") {
                if (kv.second.arr.size() != 8) { if (outError) *outError = "Queue.EnqueueReturns size != 8"; return false; }
                for (size_t i = 0; i < 8; ++i) {
                    if (!ParseU32(kv.second.arr[i], outProfile.queue.EnqueueReturns[i]) ||
                        !outProfile.queue.EnqueueReturns[i]) {
                        if (outError) *outError = "invalid Queue.EnqueueReturns entry";
                        return false;
                    }
                }
                haveEnqueueReturns = true;
            }
        } else {
            uint32_t rva = 0;
            if (!ParseU32(kv.second, rva)) {
                if (outError) *outError = "invalid RVA value for " + kv.first;
                return false;
            }
            outProfile.allRvas[kv.first] = rva;
        }
    }

    if (!BindTypedRvas(outProfile, outError)) return false;
    if (!haveInvalidateCallers) {
        outProfile.paint.InvalidateCallers = {outProfile.paint.InvalidateDirtyReturn, outProfile.paint.InvalidateFullReturn};
    }
    if (!haveEnqueueReturns) {
        if (outError) *outError = "missing Queue.EnqueueReturns array";
        return false;
    }

    // Parse constants
    const JVal* consts = mod->Get("constants");
    if (!consts || !consts->IsObject()) {
        if (outError) *outError = "missing channelA.brushLab.constants";
        return false;
    }
    auto reqConst = [&](const char* key, uint32_t& dst) -> bool {
        const JVal* cv = consts->Get(key);
        if (!cv || !ParseU32(*cv, dst) || dst == 0) {
            if (outError) *outError = std::string("missing/invalid constant: ") + key;
            return false;
        }
        return true;
    };
    if (!reqConst("imageSize", outProfile.imageSize) ||
        !reqConst("timeDateStamp", outProfile.timeDateStamp) ||
        !reqConst("textBegin", outProfile.textBegin) ||
        !reqConst("textEnd", outProfile.textEnd) ||
        !reqConst("textVirtualEnd", outProfile.textVirtualEnd) ||
        !reqConst("rdataBegin", outProfile.rdataBegin) ||
        !reqConst("rdataEnd", outProfile.rdataEnd)) {
        return false;
    }
    if (const JVal* hv = consts->Get("hostVersion"); hv && hv->IsString() && outProfile.hostVersion.empty()) {
        outProfile.hostVersion = hv->s;
    }

    // Parse guards
    const JVal* guards = mod->Get("guards");
    if (!guards || !guards->IsArray() || guards->arr.empty()) {
        if (outError) *outError = "missing/empty channelA.brushLab.guards";
        return false;
    }
    outProfile.guards.reserve(guards->arr.size());
    for (const auto& gv : guards->arr) {
        BrushGuardEntry entry;
        if (!ParseGuardEntry(gv, entry)) {
            if (outError) *outError = "malformed guard entry in channelA.brushLab";
            return false;
        }
        outProfile.guards.push_back(std::move(entry));
    }

    return true;
}

bool SelectBestCandidate(
    const std::vector<CandidateJson>& candidates,
    const std::string& expectedHostSha256,
    BrushLabRuntimeProfile& outProfile,
    std::string* outError,
    bool allowDevOverride) {
    bool hasWinner = false;
    bool winnerIsFragment = false;
    BrushLabRuntimeProfile winner;
    std::string lastErr = "no matching candidate";

    for (const auto& cand : candidates) {
        // S02: In production mode, local AppData overrides and ScanCache never enter selection.
        if (!allowDevOverride &&
            (cand.source == CspProfileV2::ProfileSource::AppDataJson ||
             cand.source == CspProfileV2::ProfileSource::ScanCache)) {
            lastErr = "untrusted_source_blocked_in_production";
            continue;
        }
        if (!allowDevOverride && cand.isFragment) {
            lastErr = "unindexed_fragment_blocked_in_production";
            continue;
        }
        BrushLabRuntimeProfile parsed;
        std::string err;
        if (!ParseBrushLabJson(
                cand.contentUtf8.data(), cand.contentUtf8.size(),
                expectedHostSha256, cand.source, cand.pathUtf8, parsed, &err)) {
            lastErr = std::move(err);
            continue;
        }
        if (cand.trustState != CspProfileV2::ProfileTrustState::Untrusted) {
            parsed.trustState = cand.trustState;
            parsed.purpose = cand.purpose;
            parsed.allowedModuleScopeMask = cand.allowedModuleScopeMask;
            parsed.trustNote = cand.trustNote;
        } else if (cand.source == CspProfileV2::ProfileSource::AppDataJson && allowDevOverride) {
            parsed.trustState = CspProfileV2::ProfileTrustState::DevOverride;
            parsed.purpose = CspProfileV2::ProfilePurpose::DevOverride;
            parsed.allowedModuleScopeMask = CspProfileV2::kProfileScopeBrushLab;
            parsed.trustNote = "dev_override";
        }
        if (!hasWinner || RanksHigher(parsed, cand.isFragment, winner, winnerIsFragment, allowDevOverride)) {
            winner = std::move(parsed);
            winnerIsFragment = cand.isFragment;
            hasWinner = true;
        }
    }
    if (!hasWinner) {
        if (outError) *outError = std::move(lastErr);
        return false;
    }
    outProfile = std::move(winner);
    return true;
}

// ============================================================================
// X01 / X02 Direct Production JSON Parser Verification Entrypoints
// ============================================================================
bool ParseJsonNumberStrict(const char* rawJson, size_t rawLen, JsonParsedNumber& out) noexcept {
    out = {};
    if (!rawJson || !rawLen) return false;
    try {
        JVal val;
        JsonParser parser(rawJson, rawLen);
        if (!parser.Parse(val)) return false;
        if (val.type == JVal::Type::Int) {
            out.kind = JsonParsedNumber::Kind::Int;
            out.i = val.i;
            return true;
        }
        if (val.type == JVal::Type::UInt) {
            out.kind = JsonParsedNumber::Kind::UInt;
            out.u = val.u;
            return true;
        }
        if (val.type == JVal::Type::Double) {
            out.kind = JsonParsedNumber::Kind::Double;
            out.d = val.d;
            return true;
        }
        return false;
    } catch (...) {
        out = {};
        return false;
    }
}

bool ParseJsonStringStrict(const char* rawJson, size_t rawLen, std::string& out) noexcept {
    out.clear();
    if (!rawJson || !rawLen) return false;
    try {
        JVal val;
        JsonParser parser(rawJson, rawLen);
        if (!parser.Parse(val) || !val.IsString()) return false;
        out = std::move(val.s);
        return true;
    } catch (...) {
        out.clear();
        return false;
    }
}

bool ParseJsonStrictForTests(const char* rawJson, size_t rawLen) noexcept {
    if (!rawJson || !rawLen) return false;
    try {
        JVal val;
        JsonParser parser(rawJson, rawLen);
        return parser.Parse(val);
    } catch (...) {
        return false;
    }
}

// ============================================================================
// S02 Profile Trust-Boundary, Index Verification & .text Code Hash Helpers
// ============================================================================
bool IsDevProfileOverrideEnabled(const std::wstring& appDataBase) noexcept {
    wchar_t envBuf[16]{};
    const DWORD n = GetEnvironmentVariableW(L"CSPPLUS_ALLOW_DEV_PROFILE_OVERRIDE", envBuf, static_cast<DWORD>(_countof(envBuf)));
    if (n > 0 && n < _countof(envBuf) &&
        (envBuf[0] == L'1' || envBuf[0] == L'y' || envBuf[0] == L'Y' || envBuf[0] == L't' || envBuf[0] == L'T')) {
        return true;
    }
    const std::wstring base = !appDataBase.empty() ? appDataBase : GetDefaultAppDataCspPlusDir();
    if (!base.empty()) {
        const std::wstring sentinel = base + L"\\ENABLE_DEV_PROFILE_OVERRIDE";
        if (GetFileAttributesW(sentinel.c_str()) != INVALID_FILE_ATTRIBUTES) {
            return true;
        }
    }
    return false;
}

bool ParseProfileIndexJson(
    const char* rawJson,
    size_t rawLen,
    std::vector<ProfileIndexEntry>& outEntries,
    std::string* outError) {
    outEntries.clear();
    if (!rawJson || !rawLen) {
        if (outError) *outError = "index_empty";
        return false;
    }
    JVal root;
    JsonParser parser(rawJson, rawLen);
    if (!parser.Parse(root) || !root.IsObject()) {
        if (outError) *outError = "index_corrupt";
        return false;
    }
    if (const JVal* sv = root.Get("schemaVersion")) {
        uint32_t schemaVer = 0;
        if (!ParseStrictJsonU32(*sv, schemaVer) || schemaVer != CspProfileV2::kSchemaVersion) {
            if (outError) *outError = "index_schema_mismatch";
            return false;
        }
    }
    const JVal* arr = root.Get("profiles");
    if (!arr || !arr->IsArray()) {
        if (outError) *outError = "index_missing_profiles";
        return false;
    }
    for (const auto& item : arr->arr) {
        if (!item.IsObject()) continue;
        ProfileIndexEntry e{};
        const JVal* sha = item.Get("sha256");
        const JVal* fsha = item.Get("fileSha256");
        const JVal* fsz = item.Get("fileSize");
        const JVal* rev = item.Get("profileRevision");
        std::array<uint8_t, 32> tmpBytes{};
        if (!sha || !sha->IsString() || !ParseSha256Hex(ToLowerAscii(sha->s), tmpBytes)) continue;
        if (!fsha || !fsha->IsString() || !ParseSha256Hex(ToLowerAscii(fsha->s), tmpBytes)) continue;
        if (!fsz || !ParseStrictJsonU64(*fsz, e.fileSize) || e.fileSize == 0) continue;
        if (!rev || !ParseStrictJsonU32(*rev, e.profileRevision) || e.profileRevision == 0) continue;
        e.sha256 = ToLowerAscii(sha->s);
        e.fileSha256 = ToLowerAscii(fsha->s);
        if (const JVal* fn = item.Get("file"); fn && fn->IsString()) e.file = fn->s;
        if (const JVal* mn = item.Get("minPluginAbi")) ParseStrictJsonU32(*mn, e.minPluginAbi);
        if (const JVal* mx = item.Get("maxPluginAbi")) ParseStrictJsonU32(*mx, e.maxPluginAbi);
        outEntries.push_back(std::move(e));
    }
    if (outEntries.empty()) {
        if (outError) *outError = "index_no_valid_entries";
        return false;
    }
    return true;
}

bool VerifyProfileAgainstIndex(
    const BrushLabRuntimeProfile& profile,
    uint64_t actualFileSize,
    const std::string& actualFileSha256,
    const std::vector<ProfileIndexEntry>& indexEntries,
    std::string* outReason) noexcept {
    try {
        const std::string wantHostSha = ToLowerAscii(profile.hostSha256);
        const std::string actualSha = ToLowerAscii(actualFileSha256);
        const std::string expectedFile = wantHostSha + ".json";
        for (const auto& e : indexEntries) {
            if (e.sha256 != wantHostSha) continue;
            if (!e.file.empty() && ToLowerAscii(e.file) != expectedFile) {
                if (outReason) *outReason = "index_filename_mismatch";
                return false;
            }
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
            if ((e.minPluginAbi != 0 && CspProfileV2::kPluginAbiVersion < e.minPluginAbi) ||
                (e.maxPluginAbi != 0 && CspProfileV2::kPluginAbiVersion > e.maxPluginAbi)) {
                if (outReason) *outReason = "index_abi_mismatch";
                return false;
            }
            if (outReason) *outReason = "index_verified";
            return true;
        }
        if (outReason) *outReason = "index_entry_missing";
        return false;
    } catch (...) {
        if (outReason) *outReason = "index_verify_exception";
        return false;
    }
}

CspProfileV2::ProfileCodeHashState EvaluateCodeSectionHashState(
    const std::string& expectedHash,
    const std::function<bool(std::string&)>& computeRuntimeHashFn,
    std::string* outActualHash) noexcept {
    try {
        if (outActualHash) outActualHash->clear();
        if (expectedHash.empty()) {
            return CspProfileV2::ProfileCodeHashState::NotConfigured;
        }
        std::array<uint8_t, 32> tmp{};
        const std::string want = ToLowerAscii(expectedHash);
        if (!ParseSha256Hex(want, tmp)) {
            return CspProfileV2::ProfileCodeHashState::Mismatch;
        }
        std::string computed;
        if (!computeRuntimeHashFn || !computeRuntimeHashFn(computed)) {
            return CspProfileV2::ProfileCodeHashState::ReadFailed;
        }
        const std::string got = ToLowerAscii(computed);
        if (outActualHash) *outActualHash = got;
        return (got == want)
                   ? CspProfileV2::ProfileCodeHashState::Verified
                   : CspProfileV2::ProfileCodeHashState::Mismatch;
    } catch (...) {
        return CspProfileV2::ProfileCodeHashState::ReadFailed;
    }
}

bool ComputeRuntimeTextSectionSha256(
    uintptr_t hostBase,
    const MemReaderFn& reader,
    std::string& outHex) noexcept {
    outHex.clear();
    if (!hostBase || !reader) return false;
    try {
        IMAGE_DOS_HEADER dos{};
        if (!reader(hostBase, &dos, sizeof(dos)) || dos.e_magic != IMAGE_DOS_SIGNATURE) return false;
        if (dos.e_lfanew <= 0 || dos.e_lfanew > 0x10000) return false;
        IMAGE_NT_HEADERS64 nt{};
        if (!reader(hostBase + static_cast<uintptr_t>(dos.e_lfanew), &nt, sizeof(nt)) ||
            nt.Signature != IMAGE_NT_SIGNATURE ||
            nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
            return false;
        }
        const uint16_t numSec = nt.FileHeader.NumberOfSections;
        if (numSec == 0 || numSec > 64) return false;
        const uintptr_t secTable = hostBase + static_cast<uintptr_t>(dos.e_lfanew) +
                                   offsetof(IMAGE_NT_HEADERS64, OptionalHeader) +
                                   nt.FileHeader.SizeOfOptionalHeader;
        std::vector<IMAGE_SECTION_HEADER> secs(numSec);
        if (!reader(secTable, secs.data(), sizeof(IMAGE_SECTION_HEADER) * numSec)) return false;

        const IMAGE_SECTION_HEADER* textSec = nullptr;
        for (const auto& s : secs) {
            if (std::memcmp(s.Name, ".text\0\0\0", 6) == 0) {
                textSec = &s;
                break;
            }
        }
        if (!textSec || textSec->Misc.VirtualSize == 0 || textSec->Misc.VirtualSize > 256u * 1024u * 1024u) {
            return false;
        }

        BCRYPT_ALG_HANDLE alg = nullptr;
        BCRYPT_HASH_HANDLE hash = nullptr;
        bool ok = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0;
        if (ok) ok = BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) >= 0;

        std::vector<uint8_t> buf(65536);
        const size_t total = textSec->Misc.VirtualSize;
        const uintptr_t secVa = hostBase + textSec->VirtualAddress;
        size_t off = 0;
        while (ok && off < total) {
            const size_t step = std::min<size_t>(buf.size(), total - off);
            if (!reader(secVa + off, buf.data(), step) ||
                BCryptHashData(hash, buf.data(), static_cast<ULONG>(step), 0) < 0) {
                ok = false;
                break;
            }
            off += step;
        }
        std::array<uint8_t, 32> digest{};
        if (ok) ok = BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) >= 0;
        if (hash) BCryptDestroyHash(hash);
        if (alg) BCryptCloseAlgorithmProvider(alg, 0);
        if (!ok) return false;

        static constexpr char kHex[] = "0123456789abcdef";
        char hex[65]{};
        for (size_t i = 0; i < 32; ++i) {
            hex[i * 2] = kHex[digest[i] >> 4];
            hex[i * 2 + 1] = kHex[digest[i] & 0x0Fu];
        }
        outHex.assign(hex, 64);
        return true;
    } catch (...) {
        outHex.clear();
        return false;
    }
}

bool EvaluateSharedViewCandidate(
    const CspProfileV2::HostProfileV2View* sharedView,
    const std::string& runningSha,
    BrushLabRuntimeProfile& outProfile,
    ProfileResolutionDecision& outDecision,
    bool& outFatalCodeHashFailure) {
    outProfile = {};
    outDecision = {};
    outFatalCodeHashFailure = false;
    if (!sharedView) {
        outDecision.reason = "shared_view_absent";
        return false;
    }
    if (sharedView->structSize < sizeof(CspProfileV2::HostProfileV2View) ||
        sharedView->abiVersion != CspProfileV2::kPluginAbiVersion) {
        outDecision.status = CspProfileV2::ModuleStatus::GuardMismatch;
        outDecision.reason = "shared_view_abi_invalid";
        outDecision.diagnostics.push_back(outDecision.reason);
        return false;
    }
    if (!sharedView->hasProfile) {
        outDecision.reason = "shared_view_no_profile";
        outDecision.diagnostics.push_back(outDecision.reason);
        return false;
    }

    const auto vTrust = static_cast<CspProfileV2::ProfileTrustState>(sharedView->trustState);
    const auto vPurpose = static_cast<CspProfileV2::ProfilePurpose>(sharedView->purpose);
    const auto vCodeHash = static_cast<CspProfileV2::ProfileCodeHashState>(sharedView->codeHashState);
    const auto vSource = static_cast<CspProfileV2::ProfileSource>(sharedView->source);

    outDecision.source = vSource;
    outDecision.trustState = vTrust;
    outDecision.purpose = vPurpose;
    outDecision.codeHashState = vCodeHash;
    outDecision.allowedModuleScopeMask = sharedView->allowedModuleScopeMask;
    if (sharedView->profilePathUtf8 && sharedView->profilePathUtf8[0]) {
        outDecision.profilePathUtf8 = sharedView->profilePathUtf8;
    }

    if (vCodeHash == CspProfileV2::ProfileCodeHashState::Mismatch ||
        vCodeHash == CspProfileV2::ProfileCodeHashState::ReadFailed) {
        outFatalCodeHashFailure = true;
        outDecision.usable = false;
        outDecision.status = CspProfileV2::ModuleStatus::GuardMismatch;
        outDecision.reason = (vCodeHash == CspProfileV2::ProfileCodeHashState::Mismatch)
                                 ? "shared_view_code_hash_mismatch"
                                 : "shared_view_code_hash_read_failed";
        outDecision.diagnostics.push_back(outDecision.reason);
        return false;
    }

    // S02: Enforce frozen Wave 0 HostProfileViewAllowsScope(view, kProfileScopeBrushLab)
    if (!CspProfileV2::HostProfileViewAllowsScope(sharedView, CspProfileV2::kProfileScopeBrushLab)) {
        outDecision.usable = false;
        outDecision.status = CspProfileV2::ModuleStatus::ProfileMissing;
        outDecision.reason = std::string("shared_view_scope_denied:trust=") +
                             CspProfileV2::ProfileTrustStateName(vTrust);
        outDecision.diagnostics.push_back(outDecision.reason);
        return false;
    }

    const std::string wantSha = ToLowerAscii(runningSha);
    std::string parseErr;
    if (sharedView->rawJsonUtf8 && sharedView->rawJsonLength > 0) {
        if (!ParseBrushLabJson(
                sharedView->rawJsonUtf8, sharedView->rawJsonLength,
                wantSha, vSource, outDecision.profilePathUtf8, outProfile, &parseErr)) {
            outDecision.usable = false;
            outDecision.status = CspProfileV2::ModuleStatus::GuardMismatch;
            outDecision.reason = "shared_view_json_invalid:" + parseErr;
            outDecision.diagnostics.push_back(outDecision.reason);
            return false;
        }
    } else if (vSource == CspProfileV2::ProfileSource::Builtin && wantSha == BrushHostProfile::HostSha256) {
        outProfile = MakeBuiltin515Profile();
    } else {
        outDecision.usable = false;
        outDecision.status = CspProfileV2::ModuleStatus::ProfileMissing;
        outDecision.reason = "shared_view_missing_brushlab_payload";
        outDecision.diagnostics.push_back(outDecision.reason);
        return false;
    }

    outProfile.source = vSource;
    outProfile.trustState = vTrust;
    outProfile.purpose = vPurpose;
    outProfile.codeHashState = vCodeHash;
    outProfile.allowedModuleScopeMask = sharedView->allowedModuleScopeMask;
    outProfile.trustNote = std::string("shared_view:") + CspProfileV2::ProfileTrustStateName(vTrust);
    if (sharedView->isPackedHost != 0) outProfile.isPackedHost = true;

    outDecision.usable = true;
    outDecision.status = CspProfileV2::ModuleStatus::Ready;
    outDecision.devOverrideUsed = (vTrust == CspProfileV2::ProfileTrustState::DevOverride);
    outDecision.reason = outProfile.trustNote;
    return true;
}

bool ResolveStandaloneProfile(
    const std::wstring& installProfilesDir,
    const std::wstring& appDataBaseDir,
    const std::string& runningSha,
    bool allowDevOverride,
    const std::function<bool(std::string&)>& computeRuntimeCodeHashFn,
    BrushLabRuntimeProfile& outProfile,
    ProfileResolutionDecision& outDecision) {
    outProfile = {};
    outDecision = {};
    outDecision.devOverrideEnabled = allowDevOverride;

    const std::string wantSha = ToLowerAscii(runningSha);
    std::array<uint8_t, 32> shaBytes{};
    if (!ParseSha256Hex(wantSha, shaBytes)) {
        outDecision.status = CspProfileV2::ModuleStatus::InitFailed;
        outDecision.reason = "invalid_host_sha256";
        outDecision.diagnostics.push_back(outDecision.reason);
        return false;
    }

    const std::wstring wsha(wantSha.begin(), wantSha.end());
    std::vector<CandidateJson> candidates;
    bool sawRejectedInstallFile = false;
    std::string installRejectReason;

    // 1. %LOCALAPPDATA%\CSPPlus\profiles\ — STRICTLY BLOCKED in production (S02)
    if (!appDataBaseDir.empty()) {
        const std::wstring appProfDir = appDataBaseDir + L"\\profiles";
        const std::wstring appMerged = appProfDir + L"\\" + wsha + L".json";
        const std::wstring appFrag = appProfDir + L"\\" + wsha + L".brushLab.json";
        const std::wstring appAuto = appProfDir + L"\\auto_" + wsha + L".json";
        if (allowDevOverride) {
            std::string content;
            if (ReadFileUtf8(appMerged, content)) {
                candidates.push_back(CandidateJson{
                    CspProfileV2::ProfileSource::AppDataJson, false, WideToUtf8(appMerged), std::move(content),
                    CspProfileV2::ProfileTrustState::DevOverride, CspProfileV2::ProfilePurpose::DevOverride,
                    CspProfileV2::kProfileScopeBrushLab, "dev_override_appdata"});
            }
            content.clear();
            if (ReadFileUtf8(appFrag, content)) {
                candidates.push_back(CandidateJson{
                    CspProfileV2::ProfileSource::AppDataJson, true, WideToUtf8(appFrag), std::move(content),
                    CspProfileV2::ProfileTrustState::DevOverride, CspProfileV2::ProfilePurpose::DevOverride,
                    CspProfileV2::kProfileScopeBrushLab, "dev_override_appdata_fragment"});
            }
        } else {
            if (FileExistsW(appMerged) || FileExistsW(appFrag)) {
                outDecision.diagnostics.push_back("appdata_blocked_in_production");
            }
            if (FileExistsW(appAuto)) {
                outDecision.diagnostics.push_back("l2_scan_cache_blocked_in_production");
            }
        }
    }

    // 2. <installDir>\profiles\<sha>.json — MUST pass index.json verification in production (S02)
    if (!installProfilesDir.empty()) {
        const std::wstring instMerged = installProfilesDir + L"\\" + wsha + L".json";
        const std::wstring instFrag = installProfilesDir + L"\\" + wsha + L".brushLab.json";
        const std::wstring idxPath = installProfilesDir + L"\\index.json";

        std::string idxText;
        std::vector<ProfileIndexEntry> idxEntries;
        std::string idxParseErr = "index_missing";
        const bool hasValidIndex = ReadFileUtf8(idxPath, idxText) &&
                                   ParseProfileIndexJson(idxText.data(), idxText.size(), idxEntries, &idxParseErr);

        if (FileExistsW(instMerged)) {
            std::string content;
            if (!ReadFileUtf8(instMerged, content)) {
                sawRejectedInstallFile = true;
                installRejectReason = "install_rejected:profile_read_failed";
                outDecision.diagnostics.push_back(installRejectReason);
            } else {
                BrushLabRuntimeProfile parsed{};
                std::string parseErr;
                if (!ParseBrushLabJson(content.data(), content.size(), wantSha,
                        CspProfileV2::ProfileSource::InstallJson, WideToUtf8(instMerged), parsed, &parseErr)) {
                    sawRejectedInstallFile = true;
                    installRejectReason = "install_rejected:profile_json_invalid:" + parseErr;
                    outDecision.diagnostics.push_back(installRejectReason);
                } else {
                    bool trustedInstall = false;
                    std::string idxReason = hasValidIndex ? "index_entry_missing" : idxParseErr;
                    if (hasValidIndex) {
                        uint64_t actualSize = 0;
                        std::string actualFileSha;
                        if (GetFileSizeBytesW(instMerged, actualSize) &&
                            ComputeFileSha256Hex(instMerged.c_str(), actualFileSha)) {
                            trustedInstall = VerifyProfileAgainstIndex(
                                parsed, actualSize, actualFileSha, idxEntries, &idxReason);
                        } else {
                            idxReason = "profile_hash_read_failed";
                        }
                    }
                    if (trustedInstall) {
                        candidates.push_back(CandidateJson{
                            CspProfileV2::ProfileSource::InstallJson, false, WideToUtf8(instMerged), std::move(content),
                            CspProfileV2::ProfileTrustState::VerifiedInstall,
                            CspProfileV2::ProfilePurpose::ProductionOfficial,
                            CspProfileV2::kProfileScopeAllOfficial, "install_index_verified"});
                    } else if (allowDevOverride) {
                        outDecision.diagnostics.push_back("install_unverified_allowed_by_dev_override:" + idxReason);
                        candidates.push_back(CandidateJson{
                            CspProfileV2::ProfileSource::InstallJson, false, WideToUtf8(instMerged), std::move(content),
                            CspProfileV2::ProfileTrustState::DevOverride,
                            CspProfileV2::ProfilePurpose::DevOverride,
                            CspProfileV2::kProfileScopeBrushLab, "dev_override_install:" + idxReason});
                    } else {
                        sawRejectedInstallFile = true;
                        installRejectReason = "install_rejected:" + idxReason;
                        outDecision.diagnostics.push_back(installRejectReason);
                    }
                }
            }
        }

        if (FileExistsW(instFrag)) {
            if (allowDevOverride) {
                std::string content;
                if (ReadFileUtf8(instFrag, content)) {
                    candidates.push_back(CandidateJson{
                        CspProfileV2::ProfileSource::InstallJson, true, WideToUtf8(instFrag), std::move(content),
                        CspProfileV2::ProfileTrustState::DevOverride,
                        CspProfileV2::ProfilePurpose::DevOverride,
                        CspProfileV2::kProfileScopeBrushLab, "dev_override_install_fragment"});
                }
            } else {
                outDecision.diagnostics.push_back("install_fragment_blocked_in_production");
            }
        }
    }

    // 3. Select winning disk candidate (if any) or fall back to CompiledBuiltin (5.1.5 only)
    bool haveCandidate = false;
    std::string selectErr;
    if (!candidates.empty()) {
        if (SelectBestCandidate(candidates, wantSha, outProfile, &selectErr, allowDevOverride)) {
            haveCandidate = true;
        } else {
            outDecision.diagnostics.push_back("candidate_selection_failed:" + selectErr);
        }
    }

    if (!haveCandidate && wantSha == BrushHostProfile::HostSha256) {
        outProfile = MakeBuiltin515Profile();
        haveCandidate = true;
    }

    if (!haveCandidate) {
        outDecision.usable = false;
        outDecision.source = CspProfileV2::ProfileSource::None;
        outDecision.trustState = CspProfileV2::ProfileTrustState::Untrusted;
        outDecision.purpose = CspProfileV2::ProfilePurpose::None;
        outDecision.allowedModuleScopeMask = CspProfileV2::kProfileScopeNone;
        if (sawRejectedInstallFile) {
            outDecision.status = CspProfileV2::ModuleStatus::GuardMismatch;
            outDecision.reason = installRejectReason;
        } else if (!outDecision.diagnostics.empty()) {
            outDecision.status = CspProfileV2::ModuleStatus::ProfileMissing;
            outDecision.reason = outDecision.diagnostics.front();
        } else {
            outDecision.status = CspProfileV2::ModuleStatus::ProfileMissing;
            outDecision.reason = "no_matching_profile";
        }
        return false;
    }

    // 4. S02 3-state runtime .text codeSectionHash verification (never report NotConfigured as Verified!)
    std::string actualCodeHash;
    const auto hashState = EvaluateCodeSectionHashState(
        outProfile.codeSectionHash, computeRuntimeCodeHashFn, &actualCodeHash);
    outProfile.codeHashState = hashState;

    outDecision.source = outProfile.source;
    outDecision.trustState = outProfile.trustState;
    outDecision.purpose = outProfile.purpose;
    outDecision.codeHashState = hashState;
    outDecision.allowedModuleScopeMask = outProfile.allowedModuleScopeMask;
    outDecision.profilePathUtf8 = outProfile.profilePathUtf8;
    outDecision.devOverrideUsed = (outProfile.trustState == CspProfileV2::ProfileTrustState::DevOverride) ||
                                  (allowDevOverride && outProfile.forceOverride);

    if (hashState == CspProfileV2::ProfileCodeHashState::Mismatch ||
        hashState == CspProfileV2::ProfileCodeHashState::ReadFailed) {
        outDecision.usable = false;
        outDecision.status = CspProfileV2::ModuleStatus::GuardMismatch;
        outDecision.reason = (hashState == CspProfileV2::ProfileCodeHashState::Mismatch)
                                 ? "code_hash_mismatch"
                                 : "code_hash_read_failed";
        outDecision.diagnostics.push_back(outDecision.reason);
        outProfile = {};
        return false;
    }

    if ((outProfile.allowedModuleScopeMask & CspProfileV2::kProfileScopeBrushLab) == 0 ||
        outProfile.trustState == CspProfileV2::ProfileTrustState::Untrusted) {
        outDecision.usable = false;
        outDecision.status = CspProfileV2::ModuleStatus::ProfileMissing;
        outDecision.reason = "trust_or_scope_denied";
        outDecision.diagnostics.push_back(outDecision.reason);
        outProfile = {};
        return false;
    }

    outDecision.usable = true;
    outDecision.status = CspProfileV2::ModuleStatus::Ready;
    outDecision.reason = outProfile.trustNote.empty() ? "profile_verified" : outProfile.trustNote;
    return true;
}

// ============================================================================
// Live Memory Guard & Structural Invariant Verification
// ============================================================================
bool LiveReadMemory(uintptr_t addr, void* out, size_t len) noexcept {
    return SehMemcpy(addr, out, len);
}

bool VerifyGuard(
    uintptr_t hostBase,
    const BrushGuardEntry& guard,
    const MemReaderFn& reader) noexcept {
    const auto& g = guard.spec;
    if (!hostBase || !g.rva || !g.len || g.len > 32 || !reader) return false;
    if (hostBase > UINTPTR_MAX - g.rva - g.len) return false;
    uint8_t actual[32]{};
    if (!reader(hostBase + g.rva, actual, g.len)) return false;

    bool bytesOk = true;
    for (uint8_t i = 0; i < g.len; ++i) {
        if ((actual[i] & g.mask[i]) != (g.bytes[i] & g.mask[i])) {
            bytesOk = false;
            break;
        }
    }
    if (!bytesOk && guard.chained && g.kind == CspProfileV2::GuardKind::Prologue && g.len >= 6 && actual[0] == 0xE9u) {
        bytesOk = true;
        for (uint8_t i = 5; i < g.len; ++i) {
            if ((actual[i] & g.mask[i]) != (g.bytes[i] & g.mask[i])) {
                bytesOk = false;
                break;
            }
        }
    }
    if (!bytesOk) return false;

    if (g.kind == CspProfileV2::GuardKind::OffsetInsn) {
        if (static_cast<size_t>(g.dispOffset) + g.dispSize > g.len) return false;
        int32_t disp = 0;
        if (g.dispSize == 1) disp = static_cast<int8_t>(actual[g.dispOffset]);
        else std::memcpy(&disp, actual + g.dispOffset, 4);
        if (disp != g.expectedDisp) return false;
    } else if (g.kind == CspProfileV2::GuardKind::CallSite || g.kind == CspProfileV2::GuardKind::DataRef) {
        if (static_cast<size_t>(g.dispOffset) + 4 > g.len || !g.expectedTargetRva) return false;
        int32_t rel = 0;
        std::memcpy(&rel, actual + g.dispOffset, 4);
        const uint8_t nextOff = g.insnLen ? g.insnLen : static_cast<uint8_t>(g.dispOffset + 4);
        const int64_t target = static_cast<int64_t>(g.rva) + static_cast<int64_t>(nextOff) + static_cast<int64_t>(rel);
        if (target != static_cast<int64_t>(g.expectedTargetRva)) return false;
    }
    return true;
}

bool VerifyAllGuards(
    uintptr_t hostBase,
    const BrushLabRuntimeProfile& profile,
    const MemReaderFn& reader,
    std::string* outFailedSymbol) noexcept {
    if (!hostBase || !profile.verified || profile.guards.empty() || !reader) {
        if (outFailedSymbol) *outFailedSymbol = "profile_not_verified_or_no_guards";
        return false;
    }
    for (const auto& g : profile.guards) {
        if (!VerifyGuard(hostBase, g, reader)) {
            if (outFailedSymbol) *outFailedSymbol = g.symbol.empty() ? "unnamed_guard" : g.symbol;
            return false;
        }
    }
    return true;
}

bool VerifyStructuralInvariants(
    uintptr_t hostBase,
    const BrushLabRuntimeProfile& p,
    const MemReaderFn& reader,
    uintptr_t pointerBase,
    std::string* outError) noexcept {
    if (!hostBase || !reader) {
        if (outError) *outError = "invalid hostBase or reader";
        return false;
    }
    const uintptr_t ptrBase = pointerBase ? pointerBase : hostBase;

    // 1. PE Header validation
    uint16_t mz = 0, machine = 0, magic = 0;
    uint32_t ntOff = 0, sig = 0, stamp = 0, imgSize = 0;
    if (!reader(hostBase, &mz, 2) || mz != IMAGE_DOS_SIGNATURE ||
        !reader(hostBase + 0x3Cu, &ntOff, 4) || ntOff == 0 || ntOff > 0x1000u ||
        !reader(hostBase + ntOff, &sig, 4) || sig != IMAGE_NT_SIGNATURE ||
        !reader(hostBase + ntOff + 4u, &machine, 2) || machine != IMAGE_FILE_MACHINE_AMD64 ||
        !reader(hostBase + ntOff + 8u, &stamp, 4) ||
        !reader(hostBase + ntOff + 24u, &magic, 2) || magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
        !reader(hostBase + ntOff + 0x50u, &imgSize, 4)) {
        if (outError) *outError = "PE header check failed";
        return false;
    }
    if (p.imageSize && imgSize != p.imageSize) {
        if (outError) *outError = "PE SizeOfImage mismatch";
        return false;
    }
    if (p.timeDateStamp && stamp != p.timeDateStamp) {
        if (outError) *outError = "PE TimeDateStamp mismatch";
        return false;
    }

    // 2. Vtable & COL cross-checks
    auto checkPtrSlot = [&](uint32_t slotRva, uint32_t expectedTargetRva, const char* label) -> bool {
        uint64_t val = 0;
        if (!reader(hostBase + slotRva, &val, 8) || val != static_cast<uint64_t>(ptrBase) + expectedTargetRva) {
            if (outError) *outError = std::string("vtable/COL mismatch: ") + label;
            return false;
        }
        return true;
    };
    if (!checkPtrSlot(p.tip.DcVtable + 0x260u, p.tip.Blit, "Tip.DcVtable+0x260") ||
        !checkPtrSlot(p.stroke.Vtable, p.stroke.Destructor, "Stroke.Vtable[0]") ||
        !checkPtrSlot(p.paint.StrokePreviewVtable - 8u, p.paint.StrokePreviewCOL, "Paint.StrokePreviewVtable[-1]") ||
        !checkPtrSlot(p.paint.StrokePreviewVtable + 0x168u, p.generator.Entry, "Paint.StrokePreviewVtable+0x168") ||
        !checkPtrSlot(p.queue.ManagerVtable - 8u, p.queue.ManagerCOL, "Queue.ManagerVtable[-1]") ||
        !checkPtrSlot(p.cancel.HostVtable - 8u, p.cancel.HostCOL, "Cancel.HostVtable[-1]") ||
        !checkPtrSlot(p.cancel.OperationVtable - 8u, p.cancel.OperationCOL, "Cancel.OperationVtable[-1]") ||
        !checkPtrSlot(p.cancel.ControlVtable - 8u, p.cancel.ControlCOL, "Cancel.ControlVtable[-1]")) {
        return false;
    }

    // 3. RTTI TypeDescriptor names + WeakCanvasHolder COL invariant
    static constexpr char kPwViewName[] = ".?AVPWView@Planeswalker@@";
    static constexpr char kWeakCanvasName[] = ".?AV?$holder@V?$weak_ptr@VPWCanvas@Planeswalker@@@boost@@@any@boost@@";
    char buf1[sizeof(kPwViewName)]{};
    char buf2[sizeof(kWeakCanvasName)]{};
    if (!reader(hostBase + p.document.PWViewTypeDescriptor + 16u, buf1, sizeof(buf1)) ||
        std::memcmp(buf1, kPwViewName, sizeof(kPwViewName)) != 0 ||
        !reader(hostBase + p.document.WeakCanvasHolderTypeDescriptor + 16u, buf2, sizeof(buf2)) ||
        std::memcmp(buf2, kWeakCanvasName, sizeof(kWeakCanvasName)) != 0) {
        if (outError) *outError = "RTTI TypeDescriptor mismatch";
        return false;
    }
    uint64_t wkColPtr = 0;
    if (!reader(hostBase + p.document.WeakCanvasHolderVtable - 8u, &wkColPtr, 8) ||
        wkColPtr < static_cast<uint64_t>(ptrBase)) {
        if (outError) *outError = "WeakCanvasHolder COL pointer unreadable";
        return false;
    }
    const uint64_t wkColRva = wkColPtr - static_cast<uint64_t>(ptrBase);
    uint32_t colVals[6]{};
    if (wkColRva > p.imageSize - sizeof(colVals) ||
        !reader(hostBase + static_cast<uintptr_t>(wkColRva), colVals, sizeof(colVals)) ||
        colVals[0] != 1u || colVals[1] != 0u ||
        colVals[3] != p.document.WeakCanvasHolderTypeDescriptor ||
        colVals[5] != static_cast<uint32_t>(wkColRva)) {
        if (outError) *outError = "WeakCanvasHolder COL layout mismatch";
        return false;
    }

    return true;
}

bool LoadAndVerifyFromJson(
    const char* rawJson,
    size_t rawLen,
    const std::string& expectedHostSha256,
    uintptr_t hostBase,
    const MemReaderFn& reader,
    BrushLabRuntimeProfile& outProfile,
    CspProfileV2::ModuleStatus& outStatus,
    uintptr_t pointerBase,
    std::string* outError) {
    outStatus = CspProfileV2::ModuleStatus::ProfileMissing;
    if (!ParseBrushLabJson(rawJson, rawLen, expectedHostSha256,
            CspProfileV2::ProfileSource::InstallJson, {}, outProfile, outError)) {
        return false;
    }
    if (!outProfile.verified) {
        outStatus = CspProfileV2::ModuleStatus::GuardMismatch;
        if (outError) *outError = "channelA.brushLab verified == false";
        return false;
    }
    std::string failedSym;
    if (!VerifyAllGuards(hostBase, outProfile, reader, &failedSym)) {
        outStatus = CspProfileV2::ModuleStatus::GuardMismatch;
        if (outError) *outError = "guard mismatch: " + failedSym;
        return false;
    }
    std::string structErr;
    if (!VerifyStructuralInvariants(hostBase, outProfile, reader, pointerBase, &structErr)) {
        outStatus = CspProfileV2::ModuleStatus::VtableMismatch;
        if (outError) *outError = std::move(structErr);
        return false;
    }
    outStatus = CspProfileV2::ModuleStatus::Ready;
    return true;
}

// ============================================================================
// Process-Wide Initialization Flow (Section 5 Compliance)
// ============================================================================
bool EnsureInitialized(uintptr_t hostBase) noexcept {
    try {
        auto& st = State();
        if (!hostBase) hostBase = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
        if (!hostBase) return false;

        std::lock_guard<std::mutex> lock(st.mu);
        if (st.ready.load(std::memory_order_acquire) && st.initializedBase == hostBase) {
            return true;
        }
        if (st.attempted && st.initializedBase == hostBase) {
            return false;
        }
        st.attempted = true;
        st.initializedBase = hostBase;

        // 1. Safe-Mode gate (Tier 3)
        if (IsStageBlockedBySafeMode("channelA.brushLab", 3u)) {
            st.status.store(CspProfileV2::ModuleStatus::SafeModeBlocked, std::memory_order_release);
            st.lastError = "blocked by CSPPlusCore safe mode (tier 3)";
            return false;
        }

        // 2. Crash breadcrumb before guard verification / hooking
        NotifyStageEnter("channelA.brushLab");

        // 3. Determine running host SHA-256 (prefer CSPMODVP shared Stage A view; fallback to BCrypt)
        const std::wstring exePath = GetHostExePath();
        std::string runningSha;
        std::array<uint8_t, 32> runningShaBytes{};
        const auto* sharedView = QuerySharedView();
        if (sharedView && sharedView->exeSha256 && sharedView->exeSha256[0]) {
            const std::string cand = ToLowerAscii(sharedView->exeSha256);
            if (ParseSha256Hex(cand, runningShaBytes)) {
                runningSha = cand;
            }
        }
        if (runningSha.empty()) {
            if (exePath.empty() || !ComputeFileSha256Hex(exePath.c_str(), runningSha, &runningShaBytes)) {
                st.status.store(CspProfileV2::ModuleStatus::InitFailed, std::memory_order_release);
                st.lastError = "failed to compute running host SHA-256";
                return false;
            }
        }

        // 4. S02 Unified Profile Resolution:
        //    (a) CSPPlusCore shared HostProfileV2View (enforcing HostProfileViewAllowsScope(..., kProfileScopeBrushLab))
        //    (b) Standalone disk resolution (production: index.json-verified install JSON or Builtin 5.1.5 ONLY;
        //        AppDataJson & L2 auto_*.json strictly gated by explicit dev override)
        const MemReaderFn reader = [](uintptr_t addr, void* out, size_t len) noexcept {
            return LiveReadMemory(addr, out, len);
        };
        const auto computeRuntimeCodeHash = [hostBase, &reader](std::string& outHex) -> bool {
            return ComputeRuntimeTextSectionSha256(hostBase, reader, outHex);
        };
        const std::wstring appDataBase = GetDefaultAppDataCspPlusDir();
        const bool allowDevOverride = IsDevProfileOverrideEnabled(appDataBase);
        const std::wstring installProfilesDir = GetInstallProfilesDirFromExe(exePath);

        BrushLabRuntimeProfile candidate{};
        ProfileResolutionDecision decision{};
        decision.devOverrideEnabled = allowDevOverride;
        bool haveCandidate = false;
        std::vector<std::string> priorDiags;

        if (sharedView && sharedView->hasProfile) {
            bool fatalCodeHash = false;
            if (EvaluateSharedViewCandidate(sharedView, runningSha, candidate, decision, fatalCodeHash)) {
                // If Core has not completed Stage B yet and profile configures codeSectionHash, verify .text now.
                if (!sharedView->stageBReady && !candidate.codeSectionHash.empty()) {
                    const auto hs = EvaluateCodeSectionHashState(candidate.codeSectionHash, computeRuntimeCodeHash);
                    candidate.codeHashState = hs;
                    decision.codeHashState = hs;
                    if (hs == CspProfileV2::ProfileCodeHashState::Mismatch ||
                        hs == CspProfileV2::ProfileCodeHashState::ReadFailed) {
                        decision.usable = false;
                        decision.status = CspProfileV2::ModuleStatus::GuardMismatch;
                        decision.reason = (hs == CspProfileV2::ProfileCodeHashState::Mismatch)
                                              ? "code_hash_mismatch"
                                              : "code_hash_read_failed";
                        st.lastDecision = decision;
                        st.status.store(CspProfileV2::ModuleStatus::GuardMismatch, std::memory_order_release);
                        st.lastError = decision.reason;
                        return false;
                    }
                }
                haveCandidate = true;
            } else {
                priorDiags = decision.diagnostics;
                if (fatalCodeHash) {
                    st.lastDecision = decision;
                    st.status.store(CspProfileV2::ModuleStatus::GuardMismatch, std::memory_order_release);
                    st.lastError = decision.reason;
                    return false;
                }
            }
        }

        if (!haveCandidate) {
            ProfileResolutionDecision standaloneDec{};
            if (ResolveStandaloneProfile(
                    installProfilesDir, appDataBase, runningSha, allowDevOverride,
                    computeRuntimeCodeHash, candidate, standaloneDec)) {
                decision = std::move(standaloneDec);
                decision.diagnostics.insert(decision.diagnostics.begin(), priorDiags.begin(), priorDiags.end());
                haveCandidate = true;
            } else {
                standaloneDec.diagnostics.insert(standaloneDec.diagnostics.begin(), priorDiags.begin(), priorDiags.end());
                decision = std::move(standaloneDec);
                // S02: L2 Semantic Auto-Resolver (reads/writes %LOCALAPPDATA%\CSPPlus\profiles\auto_<sha>.json)
                // is strictly disabled in production and permitted ONLY when explicit dev override is enabled.
                bool l2Ok = false;
                if (allowDevOverride && decision.status == CspProfileV2::ModuleStatus::ProfileMissing) {
                    l2Ok = BrushLabSemanticL2::TryResolveOrLoadLive(hostBase, runningSha);
                }
                st.lastDecision = decision;
                st.status.store(decision.status, std::memory_order_release);
                st.lastError = l2Ok
                    ? ("no L1 Profile v2 for host " + runningSha.substr(0, 16) + " (dev-override L2 auto-cache saved)")
                    : ("profile rejected/missing (" + decision.reason + ") for host " + runningSha.substr(0, 16));
                return false;
            }
        }

        if (sharedView && sharedView->isPackedHost != 0) {
            candidate.isPackedHost = true;
        }
        if (!candidate.verified) {
            decision.usable = false;
            decision.status = CspProfileV2::ModuleStatus::GuardMismatch;
            decision.reason = "channelA.brushLab_verified_false";
            st.lastDecision = decision;
            st.status.store(CspProfileV2::ModuleStatus::GuardMismatch, std::memory_order_release);
            st.lastError = "channelA.brushLab verified == false";
            return false;
        }

        // 5. Verify ALL guards and structural vtable/COL/RTTI invariants against live memory
        std::string failedSym;
        if (!VerifyAllGuards(hostBase, candidate, reader, &failedSym)) {
            decision.usable = false;
            decision.status = CspProfileV2::ModuleStatus::GuardMismatch;
            decision.reason = "live_guard_mismatch:" + failedSym;
            st.lastDecision = decision;
            st.status.store(CspProfileV2::ModuleStatus::GuardMismatch, std::memory_order_release);
            st.lastError = "live guard mismatch: " + failedSym;
            return false;
        }
        std::string structErr;
        if (!VerifyStructuralInvariants(hostBase, candidate, reader, hostBase, &structErr)) {
            decision.usable = false;
            decision.status = CspProfileV2::ModuleStatus::VtableMismatch;
            decision.reason = "live_structural_mismatch:" + structErr;
            st.lastDecision = decision;
            st.status.store(CspProfileV2::ModuleStatus::VtableMismatch, std::memory_order_release);
            st.lastError = "live structural mismatch: " + structErr;
            return false;
        }

        decision.usable = true;
        decision.status = CspProfileV2::ModuleStatus::Ready;
        st.lastDecision = std::move(decision);
        st.activeProfile = std::move(candidate);
        st.activePtr.store(&st.activeProfile, std::memory_order_release);
        const bool isUdm = (st.activeProfile.hostFamily == CspProfileV2::HostFamily::UdmPro ||
                            st.activeProfile.hostFamily == CspProfileV2::HostFamily::UdmEx);
        BrushLabR67Sampling::SetUdm405ContextLayout(isUdm);
        BrushSampling::SetUdm405ContextLayout(isUdm);
        BrushLabInput::SetUdmRootCanvasHost(isUdm);
        st.status.store(CspProfileV2::ModuleStatus::Ready, std::memory_order_release);
        st.ready.store(true, std::memory_order_release);
        st.lastError.clear();
        return true;
    } catch (...) {
        return false;
    }
}

bool EnsureHostAllowed() noexcept {
    return EnsureInitialized(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)));
}

bool IsReady() noexcept {
    return State().ready.load(std::memory_order_acquire);
}

CspProfileV2::ModuleStatus Status() noexcept {
    return State().status.load(std::memory_order_acquire);
}

const BrushLabRuntimeProfile& Active() noexcept {
    const auto* ptr = State().activePtr.load(std::memory_order_acquire);
    return *ptr;
}

const char* LastErrorSummary() noexcept {
    return State().lastError.c_str();
}

const ProfileResolutionDecision& LastDecision() noexcept {
    return State().lastDecision;
}

// ============================================================================
// Subsystem-Scoped Live Guard Verifiers
// ============================================================================
bool VerifyRuntimeGuards(uintptr_t hostBase) noexcept {
    if (!EnsureInitialized(hostBase)) return false;
    const auto& p = Active();
    if (p.source == CspProfileV2::ProfileSource::Builtin) return true;
    static constexpr const char* kSyms[] = {
        "Paint.Root", "Paint.Content", "Paint.Present", "Generator.Entry",
        "Queue.Enqueue", "Queue.Start", "Queue.Cancel", "Queue.Sync",
        "Cost.Controller", "Cost.Configure", "Cost.Prepare", "Cost.Job",
        "Cost.Worker", "Cost.Complete", "Cost.Alternate", "Cost.Notify",
        "Cost.Copy", "Cost.Subtool",
    };
    return VerifyGuardListBySymbols(hostBase, p, kSyms, _countof(kSyms), LiveReadMemory);
}

bool VerifyTipGuards(uintptr_t hostBase) noexcept {
    if (!EnsureInitialized(hostBase)) return false;
    const auto& p = Active();
    if (p.source == CspProfileV2::ProfileSource::Builtin) return true;
    static constexpr const char* kSyms[] = {
        "Tip.Draw", "Tip.Generate", "Tip.Blit", "Tip.InvalidateView",
        "Tip.CallOldRect", "Tip.CallNewRect",
        "Vram.ReaderConstruct", "Vram.ReaderBegin", "Vram.ReaderSeek", "Vram.ReaderDestroy",
    };
    return VerifyGuardListBySymbols(hostBase, p, kSyms, _countof(kSyms), LiveReadMemory);
}

bool VerifyStrokeGuards(uintptr_t hostBase) noexcept {
    if (!EnsureInitialized(hostBase)) return false;
    const auto& p = Active();
    if (p.source == CspProfileV2::ProfileSource::Builtin) return true;
    static constexpr const char* kSyms[] = {
        "Stroke.Consume", "Stroke.ReleaseResources", "Stroke.Initialize", "Stroke.Destructor",
    };
    if (!VerifyGuardListBySymbols(hostBase, p, kSyms, _countof(kSyms), LiveReadMemory)) return false;
    uintptr_t dtorSlot = 0;
    return LiveReadMemory(hostBase + p.stroke.Vtable, &dtorSlot, sizeof(dtorSlot)) &&
           dtorSlot == hostBase + p.stroke.Destructor;
}

bool VerifyStylusGuards(uintptr_t hostBase) noexcept {
    if (!EnsureInitialized(hostBase)) return false;
    const auto& p = Active();
    if (p.source == CspProfileV2::ProfileSource::Builtin) return true;
    static constexpr const char* kSyms[] = {
        "Stylus.TabletPCOnPointer", "Stylus.WintabOnMessage",
        "Stylus.TabletPCConvertPenInfo", "Stylus.GetTabletManager", "Stylus.DispatchPenEvent",
    };
    return VerifyGuardListBySymbols(hostBase, p, kSyms, _countof(kSyms), LiveReadMemory);
}

bool VerifyVramGuards(uintptr_t hostBase) noexcept {
    if (!EnsureInitialized(hostBase)) return false;
    const auto& p = Active();
    static constexpr const char* kSyms[] = {
        "Vram.PinForRead", "Vram.PinForWrite", "Vram.TileRecordCopyFrom", "Vram.TileRecordMoveFrom",
        "Vram.BlockCompress", "Vram.BlockEvictRaw", "Vram.BlockBgCompress", "Vram.TileRecordDtor",
        "Vram.TileRecordCompactOrFree", "Vram.TileRecordClear", "Vram.TileRecordResetBlock",
        "Vram.BlockSerialize", "Vram.StrokeFlushFinish", "Vram.RenderDab",
        "Vram.BlockUnpin", "Vram.ReaderConstruct", "Vram.ReaderBegin", "Vram.ReaderSeek", "Vram.ReaderDestroy",
    };
    return VerifyGuardListBySymbols(hostBase, p, kSyms, _countof(kSyms), LiveReadMemory);
}

bool VerifyVramDab2DGuards(uintptr_t hostBase) noexcept {
    if (!EnsureInitialized(hostBase)) return false;
    const auto& p = Active();
    static constexpr const char* kSyms[] = {
        "Route.HookAxis", "Route.HookQuad",
    };
    return VerifyGuardListBySymbols(hostBase, p, kSyms, _countof(kSyms), LiveReadMemory);
}

bool VerifyDocumentGuards(uintptr_t hostBase) noexcept {
    if (!EnsureInitialized(hostBase)) return false;
    const auto& p = Active();
    if (p.source == CspProfileV2::ProfileSource::Builtin) return true;
    static constexpr const char* kSyms[] = {
        "Document.SharedCopy", "Document.ReleaseControl", "Document.WeakLock",
        "Document.RootGlobal", "Document.InstanceGlobal", "Document.FactoryGlobal",
        "Document.TabKeyGlobal", "Document.ViewInfoKeyValue",
        "Document.ViewSlot288Func", "Document.PropertyTableFunc2",
    };
    return VerifyGuardListBySymbols(hostBase, p, kSyms, _countof(kSyms), LiveReadMemory);
}

bool VerifyCancelGuards(uintptr_t hostBase) noexcept {
    if (!EnsureInitialized(hostBase)) return false;
    const auto& p = Active();
    if (p.source == CspProfileV2::ProfileSource::Builtin) return true;
    static constexpr const char* kSyms[] = {
        "Cancel.Process",
    };
    if (!VerifyGuardListBySymbols(hostBase, p, kSyms, _countof(kSyms), LiveReadMemory)) return false;
    uintptr_t hCol = 0, oCol = 0, cCol = 0;
    return LiveReadMemory(hostBase + p.cancel.HostVtable - 8u, &hCol, sizeof(hCol)) &&
           hCol == hostBase + p.cancel.HostCOL &&
           LiveReadMemory(hostBase + p.cancel.OperationVtable - 8u, &oCol, sizeof(oCol)) &&
           oCol == hostBase + p.cancel.OperationCOL &&
           LiveReadMemory(hostBase + p.cancel.ControlVtable - 8u, &cCol, sizeof(cCol)) &&
           cCol == hostBase + p.cancel.ControlCOL;
}

} // namespace BrushLabProfileV2
