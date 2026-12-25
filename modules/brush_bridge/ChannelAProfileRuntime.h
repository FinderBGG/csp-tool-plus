#pragma once
/*
 * ChannelAProfileRuntime.h — Zero-Dependency Clean-Room Runtime Support for Channel A Modules
 *
 * Built exclusively on frozen Wave 0 contracts (CspPlusCoreApi.h, CspPlusExports.h)
 * and read-only HostProfileV2.h. Zero legacy third-party UI or runtime dependencies.
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <array>
#include <atomic>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "CspPlusCoreApi.h"
#include <HostProfileV2.h>

namespace ChannelAClean {

/* ============================================================================
 * 1. Win32 High-Resolution Timing (replaces legacy SDL performance timers)
 * ============================================================================ */

inline uint64_t PerfCounter() noexcept {
    LARGE_INTEGER q{};
    QueryPerformanceCounter(&q);
    return static_cast<uint64_t>(q.QuadPart);
}

inline uint64_t PerfFrequency() noexcept {
    static const uint64_t freq = []() noexcept -> uint64_t {
        LARGE_INTEGER f{};
        return (QueryPerformanceFrequency(&f) && f.QuadPart > 0)
            ? static_cast<uint64_t>(f.QuadPart) : 1ULL;
    }();
    return freq;
}

inline uint64_t TicksMs() noexcept {
    return static_cast<uint64_t>(GetTickCount64());
}

/* ============================================================================
 * 2. Safe Memory IO, Range Clamping & RAII Scoped Code Patch
 * ============================================================================ */

inline bool SafeRange(uintptr_t addr, size_t size, bool writable = false) noexcept {
    if (!addr || !size) return false;
    if (addr > (std::numeric_limits<uintptr_t>::max)() - size) return false;
    uintptr_t cur = addr;
    const uintptr_t end = addr + size;
    while (cur < end) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<LPCVOID>(cur), &mbi, sizeof(mbi)) != sizeof(mbi)) return false;
        if (mbi.State != MEM_COMMIT) return false;
        const DWORD p = mbi.Protect & 0xFFu;
        if (p == PAGE_NOACCESS || (mbi.Protect & PAGE_GUARD)) return false;
        if (writable) {
            if (p != PAGE_READWRITE && p != PAGE_WRITECOPY &&
                p != PAGE_EXECUTE_READWRITE && p != PAGE_EXECUTE_WRITECOPY) {
                return false;
            }
        } else {
            if (p != PAGE_READONLY && p != PAGE_READWRITE && p != PAGE_WRITECOPY &&
                p != PAGE_EXECUTE_READ && p != PAGE_EXECUTE_READWRITE && p != PAGE_EXECUTE_WRITECOPY) {
                return false;
            }
        }
        const uintptr_t regionEnd = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        if (regionEnd <= cur) return false;
        cur = regionEnd;
    }
    return true;
}

inline bool SafeRead(uintptr_t addr, void* out, size_t size) noexcept {
    return addr != 0 && out != nullptr && size > 0 &&
           CspPlus::CspPlusHooks::SafeRead(addr, out, size);
}

template <typename T>
inline bool SafeRead(uintptr_t addr, T& out) noexcept {
    return CspPlus::CspPlusHooks::TryGetValue<T>(addr, &out);
}

template <typename T>
inline bool SafeReadField(uintptr_t addr, T& out) noexcept {
    return CspPlus::CspPlusHooks::TryGetValue<T>(addr, &out);
}

template <typename T>
inline bool SafeReadField(uintptr_t base, uintptr_t offset, T& out) noexcept {
    if (!base || base > (std::numeric_limits<uintptr_t>::max)() - offset) return false;
    return CspPlus::CspPlusHooks::TryGetValue<T>(base + offset, &out);
}

inline bool SafeWrite(uintptr_t addr, const void* data, size_t size) noexcept {
    if (!addr || !data || !size) return false;
    DWORD oldProtect = 0;
    void* target = reinterpret_cast<void*>(addr);
    if (!CspPlus::CspPlusHooks::VirtualProtectCompat(target, size, PAGE_EXECUTE_READWRITE, &oldProtect)) {
        return false;
    }
    std::memcpy(target, data, size);
    FlushInstructionCache(GetCurrentProcess(), target, size);
    DWORD ignored = 0;
    CspPlus::CspPlusHooks::VirtualProtectCompat(target, size, oldProtect, &ignored);
    return true;
}

inline bool CheckRange(double value, double low, double high) noexcept {
    return std::isfinite(value) && value >= low && value <= high;
}

class ScopedCodePatch {
public:
    ScopedCodePatch() = default;
    ScopedCodePatch(const ScopedCodePatch&) = delete;
    ScopedCodePatch& operator=(const ScopedCodePatch&) = delete;
    ~ScopedCodePatch() { Restore(); }

    bool Apply(uintptr_t address, const void* patchBytes, size_t size) noexcept {
        Restore();
        if (!address || !patchBytes || !size) return false;
        original_.resize(size);
        if (!SafeRead(address, original_.data(), size)) {
            original_.clear();
            return false;
        }
        if (!SafeWrite(address, patchBytes, size)) {
            original_.clear();
            return false;
        }
        address_ = address;
        return true;
    }

    void Restore() noexcept {
        if (!address_ || original_.empty()) return;
        SafeWrite(address_, original_.data(), original_.size());
        address_ = 0;
        original_.clear();
    }

    bool Active() const noexcept { return address_ != 0 && !original_.empty(); }

private:
    uintptr_t address_ = 0;
    std::vector<uint8_t> original_;
};

/* ============================================================================
 * 3. Minimal Strict Zero-Dependency JSON Parser (for channelA.* constants)
 * ============================================================================ */

namespace JsonMini {

struct Value {
    enum class Kind : uint8_t { Null, Bool, Int, Double, String, Array, Object };
    Kind kind = Kind::Null;
    bool b = false;
    int64_t i = 0;
    double d = 0.0;
    std::string s;
    std::vector<Value> arr;
    std::vector<std::pair<std::string, Value>> obj;

    const Value* Find(std::string_view key) const noexcept {
        if (kind != Kind::Object) return nullptr;
        for (const auto& kv : obj) {
            if (kv.first == key) return &kv.second;
        }
        return nullptr;
    }
};

class Parser {
public:
    Parser(const char* data, size_t len) noexcept : p_(data), end_(data + len) {}

    bool Parse(Value& out) {
        SkipWs();
        if (!ParseValue(out, 0)) return false;
        SkipWs();
        return p_ == end_;
    }

private:
    const char* p_;
    const char* end_;
    static constexpr int kMaxDepth = 32;

    void SkipWs() noexcept {
        while (p_ < end_ && (*p_ == ' ' || *p_ == '\t' || *p_ == '\r' || *p_ == '\n')) ++p_;
    }

    bool ParseValue(Value& out, int depth) {
        if (depth > kMaxDepth || p_ >= end_) return false;
        SkipWs();
        if (p_ >= end_) return false;
        const char c = *p_;
        if (c == '{') return ParseObject(out, depth + 1);
        if (c == '[') return ParseArray(out, depth + 1);
        if (c == '"') { out = {}; out.kind = Value::Kind::String; return ParseString(out.s); }
        if (c == 't' && end_ - p_ >= 4 && std::memcmp(p_, "true", 4) == 0) {
            p_ += 4; out = {}; out.kind = Value::Kind::Bool; out.b = true; return true;
        }
        if (c == 'f' && end_ - p_ >= 5 && std::memcmp(p_, "false", 5) == 0) {
            p_ += 5; out = {}; out.kind = Value::Kind::Bool; out.b = false; return true;
        }
        if (c == 'n' && end_ - p_ >= 4 && std::memcmp(p_, "null", 4) == 0) {
            p_ += 4; out = {}; out.kind = Value::Kind::Null; return true;
        }
        if (c == '-' || (c >= '0' && c <= '9')) return ParseNumber(out);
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
                if (b0 == 0xEDu && b1 >= 0xA0u) return false; // UTF-16 surrogate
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

    static bool ParseHex4(const char* ptr, uint32_t& out) noexcept {
        uint32_t v = 0;
        for (int k = 0; k < 4; ++k) {
            const char h = ptr[k];
            v <<= 4;
            if (h >= '0' && h <= '9') v |= static_cast<uint32_t>(h - '0');
            else if (h >= 'a' && h <= 'f') v |= static_cast<uint32_t>(10 + h - 'a');
            else if (h >= 'A' && h <= 'F') v |= static_cast<uint32_t>(10 + h - 'A');
            else return false;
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

    bool ParseString(std::string& out) {
        if (p_ >= end_ || *p_ != '"') return false;
        ++p_;
        out.clear();
        while (p_ < end_) {
            const unsigned char c = static_cast<unsigned char>(*p_++);
            if (c == '"') return true;
            if (c < 0x20u) return false;
            if (c == '\\') {
                if (p_ >= end_) return false;
                const char e = *p_++;
                switch (e) {
                    case '"': case '\\': case '/': out.push_back(e); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        if (end_ - p_ < 4) return false;
                        uint32_t cp = 0;
                        if (!ParseHex4(p_, cp)) return false;
                        p_ += 4;
                        // X02: Reject lone low UTF-16 surrogates and malformed high surrogate pairs
                        if (cp >= 0xDC00u && cp <= 0xDFFFu) return false;
                        if (cp >= 0xD800u && cp <= 0xDBFFu) {
                            if (end_ - p_ < 6 || p_[0] != '\\' || p_[1] != 'u') return false;
                            uint32_t lo = 0;
                            if (!ParseHex4(p_ + 2, lo) || lo < 0xDC00u || lo > 0xDFFFu) return false;
                            p_ += 6;
                            cp = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
                        }
                        AppendUtf8(out, cp);
                        break;
                    }
                    default: return false;
                }
            } else if (c >= 0x80u) {
                const char* seqStart = p_ - 1;
                size_t seqLen = 0;
                if (c >= 0xC2u && c <= 0xDFu) seqLen = 2;
                else if (c >= 0xE0u && c <= 0xEFu) seqLen = 3;
                else if (c >= 0xF0u && c <= 0xF4u) seqLen = 4;
                else return false;
                if (static_cast<size_t>(end_ - seqStart) < seqLen) return false;
                if (!IsValidUtf8(std::string_view(seqStart, seqLen))) return false;
                out.append(seqStart, seqLen);
                p_ = seqStart + seqLen;
            } else {
                out.push_back(static_cast<char>(c));
            }
        }
        return false;
    }

    bool ParseNumber(Value& out) {
        const char* start = p_;
        if (p_ < end_ && *p_ == '-') ++p_;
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
            isFloat = true; ++p_;
            if (p_ >= end_ || *p_ < '0' || *p_ > '9') return false;
            while (p_ < end_ && *p_ >= '0' && *p_ <= '9') ++p_;
        }
        if (p_ < end_ && (*p_ == 'e' || *p_ == 'E')) {
            isFloat = true; ++p_;
            if (p_ < end_ && (*p_ == '+' || *p_ == '-')) ++p_;
            if (p_ >= end_ || *p_ < '0' || *p_ > '9') return false;
            while (p_ < end_ && *p_ >= '0' && *p_ <= '9') ++p_;
        }
        // X01: Locale-independent number parsing via std::from_chars (immune to LC_NUMERIC)
        const char* last = p_;
        out = {};
        if (!isFloat) {
            int64_t iv = 0;
            const auto ires = std::from_chars(start, last, iv, 10);
            if (ires.ec == std::errc{} && ires.ptr == last) {
                out.kind = Value::Kind::Int;
                out.i = iv;
                return true;
            }
        }
        double dv = 0.0;
        const auto dres = std::from_chars(start, last, dv);
        if (dres.ec != std::errc{} || dres.ptr != last || !std::isfinite(dv)) {
            return false;
        }
        out.kind = Value::Kind::Double;
        out.d = dv;
        return true;
    }

    bool ParseArray(Value& out, int depth) {
        ++p_;
        out = {};
        out.kind = Value::Kind::Array;
        SkipWs();
        if (p_ < end_ && *p_ == ']') { ++p_; return true; }
        for (;;) {
            Value elem;
            if (!ParseValue(elem, depth)) return false;
            out.arr.push_back(std::move(elem));
            SkipWs();
            if (p_ >= end_) return false;
            if (*p_ == ']') { ++p_; return true; }
            if (*p_ != ',') return false;
            ++p_;
        }
    }

    bool ParseObject(Value& out, int depth) {
        ++p_;
        out = {};
        out.kind = Value::Kind::Object;
        SkipWs();
        if (p_ < end_ && *p_ == '}') { ++p_; return true; }
        for (;;) {
            SkipWs();
            std::string key;
            if (!ParseString(key)) return false;
            SkipWs();
            if (p_ >= end_ || *p_ != ':') return false;
            ++p_;
            Value val;
            if (!ParseValue(val, depth)) return false;
            out.obj.emplace_back(std::move(key), std::move(val));
            SkipWs();
            if (p_ >= end_) return false;
            if (*p_ == '}') { ++p_; return true; }
            if (*p_ != ',') return false;
            ++p_;
        }
    }
};

inline bool ParseU64(const Value& v, uint64_t& out) noexcept {
    if (v.kind == Value::Kind::Int) {
        if (v.i < 0) return false;
        out = static_cast<uint64_t>(v.i);
        return true;
    }
    if (v.kind == Value::Kind::String) {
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

inline bool ParseU32(const Value& v, uint32_t& out) noexcept {
    uint64_t tmp = 0;
    if (!ParseU64(v, tmp) || tmp > 0xFFFFFFFFull) return false;
    out = static_cast<uint32_t>(tmp);
    return true;
}

inline bool ParseI32(const Value& v, int32_t& out) noexcept {
    if (v.kind == Value::Kind::Int) {
        if (v.i < INT32_MIN || v.i > INT32_MAX) return false;
        out = static_cast<int32_t>(v.i);
        return true;
    }
    if (v.kind == Value::Kind::String) {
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

inline bool ParseHexBytes(const std::string& hex, std::array<unsigned char, 6>& out, uint8_t& outLen) noexcept {
    out.fill(0);
    outLen = 0;
    size_t i = 0;
    const size_t n = hex.size();
    auto nib = [](char c, uint8_t& v) noexcept -> bool {
        if (c >= '0' && c <= '9') { v = static_cast<uint8_t>(c - '0'); return true; }
        if (c >= 'a' && c <= 'f') { v = static_cast<uint8_t>(10 + c - 'a'); return true; }
        if (c >= 'A' && c <= 'F') { v = static_cast<uint8_t>(10 + c - 'A'); return true; }
        return false;
    };
    while (i < n) {
        while (i < n && (hex[i] == ' ' || hex[i] == '\t' || hex[i] == ',')) ++i;
        if (i >= n) break;
        if (outLen >= 6 || i + 1 >= n) return false;
        uint8_t hi = 0, lo = 0;
        if (!nib(hex[i], hi) || !nib(hex[i + 1], lo)) return false;
        i += 2;
        out[outLen++] = static_cast<unsigned char>((hi << 4) | lo);
    }
    return outLen >= 2;
}

} // namespace JsonMini

/* ============================================================================
 * 4. Channel A Profile Cache (reads HostProfileV2View in-process, zero JsonCpp)
 * ============================================================================ */

struct ChannelAConstants {
    bool loaded = false;
    const char* sourceJsonPtr = nullptr;
    size_t sourceJsonLen = 0;
    bool coreVerified = false;
    bool freeTransformVerified = false;
    bool brushLabVerified = false;
    int32_t timelapseDialogIdDelta = 0;
    uint32_t layerCanvasRequestAbi = 2u;
    uint32_t brushTextBegin = 0;
    uint32_t brushTextEnd = 0;
    std::unordered_map<uint32_t, uint32_t> canonicalRvas;
    std::unordered_map<uint32_t, std::array<unsigned char, 6>> patchOriginals;
    std::unordered_map<std::string, uint32_t> coreRvas;
    std::unordered_map<std::string, uint32_t> freeTransformRvas;
    std::unordered_map<std::string, uint32_t> brushLabRvas;
};

class ProfileCache {
public:
    static ProfileCache& Instance() noexcept {
        static ProfileCache s;
        return s;
    }

    void EnsureLoaded() noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto* view = CspPlus::CspPlusAddresses::ProfileView();
        if (!CspProfileV2::HostProfileViewAllowsScope(view, CspProfileV2::kProfileScopeChannelACore)) {
            return;
        }
        if (!view->rawJsonUtf8 || !view->rawJsonLength) return;
        if (data_.loaded && data_.sourceJsonPtr == view->rawJsonUtf8 && data_.sourceJsonLen == view->rawJsonLength) {
            return;
        }
        LoadFromJsonLocked(view->rawJsonUtf8, view->rawJsonLength);
    }

    // Direct JSON loader for unit tests without needing a live host process.
    bool LoadFromJsonForTests(const char* rawJson, size_t len) noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        return LoadFromJsonLocked(rawJson, len);
    }

    void ResetForTests() noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        data_ = {};
    }

    bool HasVerifiedCore() noexcept {
        EnsureLoaded();
        if (CspPlus::CspPlusAddresses::HasVerifiedModule("channelA.core")) return true;
        std::lock_guard<std::mutex> lock(mutex_);
        return data_.coreVerified;
    }

    bool HasVerifiedFreeTransform() noexcept {
        EnsureLoaded();
        if (CspPlus::CspPlusAddresses::HasVerifiedModule("channelA.freeTransform")) return true;
        std::lock_guard<std::mutex> lock(mutex_);
        return data_.freeTransformVerified;
    }

    bool HasVerifiedBrushLab() noexcept {
        EnsureLoaded();
        if (CspPlus::CspPlusAddresses::HasVerifiedModule("channelA.brushLab")) return true;
        std::lock_guard<std::mutex> lock(mutex_);
        return data_.brushLabVerified;
    }

    uint32_t LookupBrushLabRva(const char* key) noexcept {
        if (!key || !*key) return 0;
        if (const uint32_t r = CspPlus::CspPlusAddresses::GetModuleRva("channelA.brushLab", key, 0); r != 0) return r;
        EnsureLoaded();
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = data_.brushLabRvas.find(key);
        return it != data_.brushLabRvas.end() ? it->second : 0;
    }

    uint32_t LookupFreeTransformRva(const char* key) noexcept {
        if (!key || !*key) return 0;
        if (const uint32_t r = CspPlus::CspPlusAddresses::GetModuleRva("channelA.freeTransform", key, 0); r != 0) return r;
        EnsureLoaded();
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = data_.freeTransformRvas.find(key);
        return it != data_.freeTransformRvas.end() ? it->second : 0;
    }

    uint32_t LookupCoreRva(const char* key) noexcept {
        if (!key || !*key) return 0;
        if (const uint32_t r = CspPlus::CspPlusAddresses::GetCoreRva(key, 0); r != 0) return r;
        if (const uint32_t r = CspPlus::CspPlusAddresses::GetModuleRva("channelA.core", key, 0); r != 0) return r;
        EnsureLoaded();
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = data_.coreRvas.find(key);
        return it != data_.coreRvas.end() ? it->second : 0;
    }

    void* LookupCoreAddress(const char* key) noexcept {
        if (void* p = CspPlus::CspPlusAddresses::GetCoreAddress(key)) return p;
        const uint32_t rva = LookupCoreRva(key);
        const uintptr_t base = CspPlus::CspPlusHooks::GetBaseAddr();
        return (rva && base) ? reinterpret_cast<void*>(base + rva) : nullptr;
    }

    uint32_t LookupCanonicalRva(uint32_t canonical510Rva) noexcept {
        if (!canonical510Rva) return 0;
        EnsureLoaded();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto it = data_.canonicalRvas.find(canonical510Rva);
            if (it != data_.canonicalRvas.end()) return it->second;
        }
        // On CSP 5.1.0, canonical RVAs are identity-mapped.
        const auto sha = CspPlus::CspPlusAddresses::ExeSha256();
        if (sha == "fa35039c92af8472fd77de789a0f978c41a0946f9e707e945fdf37b3d69544ee" ||
            sha == "9cc2f3816539df7c46b477ae1d3adcf3f4c00c4364a9603ca62410ab017673c6") {
            return canonical510Rva;
        }
        return 0;
    }

    bool LookupPatchOriginal(uint32_t canonical510Rva, std::array<unsigned char, 6>& out) noexcept {
        EnsureLoaded();
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = data_.patchOriginals.find(canonical510Rva);
        if (it == data_.patchOriginals.end()) return false;
        out = it->second;
        return true;
    }

    int32_t TimelapseDialogIdDelta() noexcept {
        EnsureLoaded();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (data_.loaded) return data_.timelapseDialogIdDelta;
        }
        return static_cast<int32_t>(CspPlus::CspPlusAddresses::GetModuleIntConst("channelA.core", "timelapseDialogIdDelta", 0));
    }

    uint32_t LayerCanvasRequestAbi() noexcept {
        EnsureLoaded();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (data_.loaded) return data_.layerCanvasRequestAbi;
        }
        const int64_t v = CspPlus::CspPlusAddresses::GetModuleIntConst("channelA.core", "layerCanvasRequestAbi", 2);
        return (v == 4) ? 4u : 2u;
    }

    uint32_t BrushTextBegin() noexcept {
        EnsureLoaded();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (data_.brushTextBegin) return data_.brushTextBegin;
        }
        return static_cast<uint32_t>(CspPlus::CspPlusAddresses::GetModuleIntConst("channelA.brushLab", "textBegin", 0));
    }

    uint32_t BrushTextEnd() noexcept {
        EnsureLoaded();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (data_.brushTextEnd) return data_.brushTextEnd;
        }
        return static_cast<uint32_t>(CspPlus::CspPlusAddresses::GetModuleIntConst("channelA.brushLab", "textEnd", 0));
    }

private:
    bool LoadFromJsonLocked(const char* rawJson, size_t len) noexcept {
        data_ = {};
        data_.sourceJsonPtr = rawJson;
        data_.sourceJsonLen = len;
        if (!rawJson || !len) return false;
        try {
            JsonMini::Value root;
            JsonMini::Parser parser(rawJson, len);
            if (!parser.Parse(root)) return false;
            const auto* mods = root.Find("modules");
            if (!mods || mods->kind != JsonMini::Value::Kind::Object) return false;

            auto readRvaMap = [](const JsonMini::Value* mod, std::unordered_map<std::string, uint32_t>& dst) {
                if (!mod) return;
                const auto* rvas = mod->Find("rvas");
                if (!rvas || rvas->kind != JsonMini::Value::Kind::Object) return;
                for (const auto& kv : rvas->obj) {
                    uint32_t val = 0;
                    if (JsonMini::ParseU32(kv.second, val) && val) dst[kv.first] = val;
                }
            };

            if (const auto* core = mods->Find("channelA.core")) {
                const auto* ver = core->Find("verified");
                data_.coreVerified = (!ver || ver->kind != JsonMini::Value::Kind::Bool || ver->b);
                readRvaMap(core, data_.coreRvas);
                if (const auto* cons = core->Find("constants"); cons && cons->kind == JsonMini::Value::Kind::Object) {
                    if (const auto* cmap = cons->Find("canonicalRvas"); cmap && cmap->kind == JsonMini::Value::Kind::Object) {
                        for (const auto& kv : cmap->obj) {
                            JsonMini::Value k; k.kind = JsonMini::Value::Kind::String; k.s = kv.first;
                            uint32_t src = 0, dst = 0;
                            if (JsonMini::ParseU32(k, src) && JsonMini::ParseU32(kv.second, dst) && src && dst) {
                                data_.canonicalRvas[src] = dst;
                            }
                        }
                    }
                    if (const auto* pmap = cons->Find("patchOriginals"); pmap && pmap->kind == JsonMini::Value::Kind::Object) {
                        for (const auto& kv : pmap->obj) {
                            JsonMini::Value k; k.kind = JsonMini::Value::Kind::String; k.s = kv.first;
                            uint32_t src = 0;
                            std::array<unsigned char, 6> arr{};
                            uint8_t byteLen = 0;
                            if (JsonMini::ParseU32(k, src) && src &&
                                kv.second.kind == JsonMini::Value::Kind::String &&
                                JsonMini::ParseHexBytes(kv.second.s, arr, byteLen)) {
                                data_.patchOriginals[src] = arr;
                            }
                        }
                    }
                    if (const auto* d = cons->Find("timelapseDialogIdDelta")) {
                        int32_t dv = 0;
                        if (JsonMini::ParseI32(*d, dv)) data_.timelapseDialogIdDelta = dv;
                    }
                    if (const auto* abi = cons->Find("layerCanvasRequestAbi")) {
                        uint32_t av = 0;
                        if (JsonMini::ParseU32(*abi, av) && (av == 2u || av == 4u)) data_.layerCanvasRequestAbi = av;
                    }
                }
            }
            if (const auto* ft = mods->Find("channelA.freeTransform")) {
                const auto* ver = ft->Find("verified");
                data_.freeTransformVerified = (!ver || ver->kind != JsonMini::Value::Kind::Bool || ver->b);
                readRvaMap(ft, data_.freeTransformRvas);
            }
            if (const auto* bl = mods->Find("channelA.brushLab")) {
                const auto* ver = bl->Find("verified");
                data_.brushLabVerified = (!ver || ver->kind != JsonMini::Value::Kind::Bool || ver->b);
                readRvaMap(bl, data_.brushLabRvas);
                if (const auto* cons = bl->Find("constants"); cons && cons->kind == JsonMini::Value::Kind::Object) {
                    if (const auto* tb = cons->Find("textBegin")) JsonMini::ParseU32(*tb, data_.brushTextBegin);
                    if (const auto* te = cons->Find("textEnd")) JsonMini::ParseU32(*te, data_.brushTextEnd);
                }
            }
            data_.loaded = true;
            return true;
        } catch (...) {
            return false;
        }
    }

    std::mutex mutex_;
    ChannelAConstants data_;
};

/* ============================================================================
 * 5. Host Family / Version Predicates
 * ============================================================================ */

inline bool IsUdm() noexcept {
    return CspPlus::CspPlusAddresses::Family() == CspProfileV2::HostFamily::UdmPro;
}

inline bool IsCsp() noexcept {
    return CspPlus::CspPlusAddresses::Family() == CspProfileV2::HostFamily::CspEx;
}

inline bool IsCsp515() noexcept {
    return CspPlus::CspPlusAddresses::ExeSha256() ==
           "6a80a8ff77f1b58cfbab73af6b7b3319706e0a6cbbbc44e87f09845ff5a31946";
}

inline bool IsCsp510() noexcept {
    const auto sha = CspPlus::CspPlusAddresses::ExeSha256();
    return sha == "fa35039c92af8472fd77de789a0f978c41a0946f9e707e945fdf37b3d69544ee" ||
           sha == "9cc2f3816539df7c46b477ae1d3adcf3f4c00c4364a9603ca62410ab017673c6";
}

inline bool IsCsp501() noexcept {
    const auto ver = CspPlus::CspPlusAddresses::ProductVersion();
    return IsCsp() && ver.size() >= 5 && ver.substr(0, 5) == "5.0.1";
}

inline bool IsCsp50x() noexcept {
    const auto ver = CspPlus::CspPlusAddresses::ProductVersion();
    return IsCsp() && ver.size() >= 4 && ver.substr(0, 4) == "5.0.";
}

inline bool IsUdm405() noexcept {
    return IsUdm();
}

inline std::string HostDisplayName() {
    const auto sv = CspPlus::CspPlusAddresses::DisplayName();
    return sv.empty() ? std::string("CLIP STUDIO PAINT") : std::string(sv);
}

inline uint32_t ResolveCanonicalRva(uint32_t canonical510Rva) noexcept {
    return ProfileCache::Instance().LookupCanonicalRva(canonical510Rva);
}

} // namespace ChannelAClean
