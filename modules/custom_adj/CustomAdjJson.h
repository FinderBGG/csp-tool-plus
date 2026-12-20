#pragma once
/*
 * CustomAdjJson.h — Self-Authored Lightweight Zero-Dependency JSON DOM / Parser / Serializer
 *
 * Clean-room replacement for JsonCpp in CustomAdjustmentLayerLocator (same design family
 * as HostProfileV2Loader.h). Zero external dependencies; strict RFC 8259 parser with
 * deterministic serialization and depth/malformed-input guards.
 */

#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace CustomAdjJson
{

enum class IntReadStatus : uint8_t
{
    Ok = 0,
    Missing,
    TypeError,
    RangeError,
    PrecisionError
};

class Node
{
public:
    enum class Type : uint8_t
    {
        Null,
        Bool,
        Int,
        UInt,
        Double,
        String,
        Array,
        Object
    };

    Node() noexcept = default;
    Node(std::nullptr_t) noexcept : type_(Type::Null) {}
    Node(bool b) noexcept : type_(Type::Bool), boolVal_(b) {}
    Node(int32_t v) noexcept : type_(Type::Int), intVal_(v) {}
    Node(int64_t v) noexcept : type_(Type::Int), intVal_(v) {}
    Node(uint32_t v) noexcept : type_(Type::UInt), uintVal_(v) {}
    Node(uint64_t v) noexcept : type_(Type::UInt), uintVal_(v) {}
    Node(double v) noexcept : type_(Type::Double), doubleVal_(v) {}
    Node(const char* s) : type_(Type::String), strVal_(s ? s : "") {}
    Node(std::string s) : type_(Type::String), strVal_(std::move(s)) {}
    Node(std::string_view s) : type_(Type::String), strVal_(s) {}

    static Node MakeObject()
    {
        Node v;
        v.type_ = Type::Object;
        return v;
    }

    static Node MakeArray()
    {
        Node v;
        v.type_ = Type::Array;
        return v;
    }

    static Node MakeOverflowDouble(double v) noexcept
    {
        Node n(v);
        n.intOverflow_ = true;
        return n;
    }

    static Node MakeParsedDouble(double v, std::string rawToken, bool intOverflow = false)
    {
        Node n(v);
        n.intOverflow_ = intOverflow;
        n.rawNumber_ = std::move(rawToken);
        return n;
    }

    static const char* TypeName(Type t) noexcept
    {
        switch (t)
        {
        case Type::Null:   return "null";
        case Type::Bool:   return "bool";
        case Type::Int:    return "int64";
        case Type::UInt:   return "uint64";
        case Type::Double: return "double";
        case Type::String: return "string";
        case Type::Array:  return "array";
        case Type::Object: return "object";
        }
        return "unknown";
    }

    Type GetType() const noexcept { return type_; }
    bool IsNull() const noexcept { return type_ == Type::Null; }
    bool IsBool() const noexcept { return type_ == Type::Bool; }
    bool IsInt() const noexcept { return type_ == Type::Int; }
    bool IsUInt() const noexcept { return type_ == Type::UInt; }
    bool IsIntegral() const noexcept { return type_ == Type::Int || type_ == Type::UInt; }
    bool IsNumber() const noexcept { return type_ == Type::Int || type_ == Type::UInt || type_ == Type::Double; }
    bool IsString() const noexcept { return type_ == Type::String; }
    bool IsArray() const noexcept { return type_ == Type::Array; }
    bool IsObject() const noexcept { return type_ == Type::Object; }

    bool AsBool(bool fallback = false) const noexcept
    {
        if (type_ == Type::Bool) return boolVal_;
        if (type_ == Type::Int) return intVal_ != 0;
        if (type_ == Type::UInt) return uintVal_ != 0;
        return fallback;
    }

    int64_t RawInt64() const noexcept { return intVal_; }
    uint64_t RawUInt64() const noexcept { return uintVal_; }
    bool IsIntegerOverflowedDouble() const noexcept { return type_ == Type::Double && intOverflow_; }
    const std::string& RawNumberLexeme() const noexcept { return rawNumber_; }

    // Exact arbitrary-precision decimal integer evaluation on a parsed JSON numeric lexeme.
    // Avoids IEEE-754 double rounding loss (e.g. 1.0000000000000001 or 2147483647.00000001
    // rounding to an integer in double before integrality check).
    static IntReadStatus EvaluateDecimalInteger(std::string_view token, bool& outIsNeg, uint64_t& outMag,
        const char*& outReason) noexcept
    {
        outIsNeg = false;
        outMag = 0;
        outReason = nullptr;
        const size_t n = token.size();
        size_t i = 0;
        if (i < n && token[i] == '-')
        {
            outIsNeg = true;
            ++i;
        }
        const size_t intBegin = i;
        while (i < n && token[i] >= '0' && token[i] <= '9')
            ++i;
        const size_t intEnd = i;
        if (intEnd == intBegin)
        {
            outReason = "precision error: invalid decimal numeric token";
            return IntReadStatus::PrecisionError;
        }

        size_t fracBegin = i;
        size_t fracEnd = i;
        if (i < n && token[i] == '.')
        {
            ++i;
            fracBegin = i;
            while (i < n && token[i] >= '0' && token[i] <= '9')
                ++i;
            fracEnd = i;
            if (fracEnd == fracBegin)
            {
                outReason = "precision error: invalid fractional numeric token";
                return IntReadStatus::PrecisionError;
            }
        }

        int64_t expVal = 0;
        if (i < n && (token[i] == 'e' || token[i] == 'E'))
        {
            ++i;
            bool expNeg = false;
            if (i < n && (token[i] == '+' || token[i] == '-'))
            {
                expNeg = (token[i] == '-');
                ++i;
            }
            const size_t expBegin = i;
            constexpr int64_t kMaxAbsExp = 1000000000LL;
            int64_t expMag = 0;
            while (i < n && token[i] >= '0' && token[i] <= '9')
            {
                if (expMag < kMaxAbsExp)
                    expMag = expMag * 10 + static_cast<int64_t>(token[i] - '0');
                ++i;
            }
            if (i == expBegin)
            {
                outReason = "precision error: invalid exponent in numeric token";
                return IntReadStatus::PrecisionError;
            }
            expVal = expNeg ? -expMag : expMag;
        }

        if (i != n)
        {
            outReason = "precision error: trailing characters in numeric token";
            return IntReadStatus::PrecisionError;
        }

        const size_t intLen = intEnd - intBegin;
        const size_t fracLen = fracEnd - fracBegin;
        const size_t totalDigits = intLen + fracLen;
        auto digitAt = [&](size_t idx) noexcept -> char {
            return (idx < intLen) ? token[intBegin + idx] : token[fracBegin + (idx - intLen)];
        };

        size_t firstNz = static_cast<size_t>(-1);
        size_t lastNz = static_cast<size_t>(-1);
        for (size_t k = 0; k < totalDigits; ++k)
        {
            if (digitAt(k) != '0')
            {
                if (firstNz == static_cast<size_t>(-1))
                    firstNz = k;
                lastNz = k;
            }
        }

        // All digits are zero (e.g. 0.0, -0.0, 0e0, 0e100) -> exact integer 0
        if (firstNz == static_cast<size_t>(-1))
        {
            outIsNeg = false;
            outMag = 0;
            return IntReadStatus::Ok;
        }

        const int64_t lowestPower = static_cast<int64_t>(intLen) - 1 - static_cast<int64_t>(lastNz) + expVal;
        if (lowestPower < 0)
        {
            outReason = "precision error: non-integer decimal literal has non-zero fractional digits";
            return IntReadStatus::PrecisionError;
        }

        const int64_t highestPower = static_cast<int64_t>(intLen) - 1 - static_cast<int64_t>(firstNz) + expVal;
        if (highestPower > 19)
        {
            outReason = "range error: decimal integer literal exceeds 64-bit integer range";
            return IntReadStatus::RangeError;
        }

        uint64_t mag = 0;
        constexpr uint64_t kMaxU64 = (std::numeric_limits<uint64_t>::max)();
        for (size_t k = firstNz; k <= lastNz; ++k)
        {
            const uint64_t d = static_cast<uint64_t>(digitAt(k) - '0');
            if (mag > (kMaxU64 - d) / 10ull)
            {
                outReason = "range error: decimal integer literal exceeds 64-bit integer range";
                return IntReadStatus::RangeError;
            }
            mag = mag * 10ull + d;
        }
        for (int64_t p = 0; p < lowestPower; ++p)
        {
            if (mag > kMaxU64 / 10ull)
            {
                outReason = "range error: decimal integer literal exceeds 64-bit integer range";
                return IntReadStatus::RangeError;
            }
            mag *= 10ull;
        }

        outMag = mag;
        return IntReadStatus::Ok;
    }

    IntReadStatus TryAsInt64(int64_t& out, std::string* err = nullptr, const char* fieldName = nullptr) const
    {
        auto fail = [&](IntReadStatus st, const char* reason) -> IntReadStatus {
            if (err)
            {
                err->clear();
                if (fieldName && *fieldName)
                {
                    *err += "field '";
                    *err += fieldName;
                    *err += "': ";
                }
                *err += reason;
            }
            return st;
        };

        if (type_ == Type::Int)
        {
            out = intVal_;
            return IntReadStatus::Ok;
        }
        if (type_ == Type::UInt)
        {
            if (uintVal_ > static_cast<uint64_t>((std::numeric_limits<int64_t>::max)()))
                return fail(IntReadStatus::RangeError, "range error: unsigned integer exceeds int64 max");
            out = static_cast<int64_t>(uintVal_);
            return IntReadStatus::Ok;
        }
        if (type_ == Type::Double)
        {
            if (!rawNumber_.empty())
            {
                bool isNeg = false;
                uint64_t mag = 0;
                const char* reason = nullptr;
                const IntReadStatus decSt = EvaluateDecimalInteger(rawNumber_, isNeg, mag, reason);
                if (decSt != IntReadStatus::Ok)
                    return fail(decSt, reason ? reason : "invalid decimal integer literal");
                constexpr uint64_t kMaxPosI64 = static_cast<uint64_t>((std::numeric_limits<int64_t>::max)());
                constexpr uint64_t kMaxNegI64Mag = kMaxPosI64 + 1ull;
                if (isNeg)
                {
                    if (mag > kMaxNegI64Mag)
                        return fail(IntReadStatus::RangeError, "range error: decimal integer literal below int64 min");
                    out = (mag == kMaxNegI64Mag)
                        ? (std::numeric_limits<int64_t>::min)()
                        : -static_cast<int64_t>(mag);
                    return IntReadStatus::Ok;
                }
                if (mag > kMaxPosI64)
                    return fail(IntReadStatus::RangeError, "range error: decimal integer literal exceeds int64 max");
                out = static_cast<int64_t>(mag);
                return IntReadStatus::Ok;
            }
            if (intOverflow_)
                return fail(IntReadStatus::RangeError, "range error: integer literal overflowed int64 range");
            if (!std::isfinite(doubleVal_))
                return fail(IntReadStatus::RangeError, "range error: non-finite floating-point value");
            if (std::trunc(doubleVal_) != doubleVal_)
                return fail(IntReadStatus::PrecisionError, "precision error: non-integer floating-point value");
            // 2^63 == 9223372036854775808.0 is strictly out of signed int64_t range on the positive side
            constexpr double kTwoPow63 = 9223372036854775808.0;
            constexpr double kMaxExactIntDouble = 9007199254740992.0; // 2^53
            if (doubleVal_ < -kTwoPow63 || doubleVal_ >= kTwoPow63)
                return fail(IntReadStatus::RangeError, "range error: floating-point value outside int64 range");
            if (std::fabs(doubleVal_) > kMaxExactIntDouble)
                return fail(IntReadStatus::PrecisionError, "precision error: floating-point value exceeds exact 53-bit integer precision");
            out = static_cast<int64_t>(doubleVal_);
            return IntReadStatus::Ok;
        }
        if (err)
        {
            err->clear();
            if (fieldName && *fieldName)
            {
                *err += "field '";
                *err += fieldName;
                *err += "': ";
            }
            *err += "type error: expected integer, got ";
            *err += TypeName(type_);
        }
        return IntReadStatus::TypeError;
    }

    IntReadStatus TryAsUInt64(uint64_t& out, std::string* err = nullptr, const char* fieldName = nullptr) const
    {
        auto fail = [&](IntReadStatus st, const char* reason) -> IntReadStatus {
            if (err)
            {
                err->clear();
                if (fieldName && *fieldName)
                {
                    *err += "field '";
                    *err += fieldName;
                    *err += "': ";
                }
                *err += reason;
            }
            return st;
        };

        if (type_ == Type::UInt)
        {
            out = uintVal_;
            return IntReadStatus::Ok;
        }
        if (type_ == Type::Int)
        {
            if (intVal_ < 0)
                return fail(IntReadStatus::RangeError, "range error: negative integer cannot be read as uint64");
            out = static_cast<uint64_t>(intVal_);
            return IntReadStatus::Ok;
        }
        if (type_ == Type::Double)
        {
            if (!rawNumber_.empty())
            {
                bool isNeg = false;
                uint64_t mag = 0;
                const char* reason = nullptr;
                const IntReadStatus decSt = EvaluateDecimalInteger(rawNumber_, isNeg, mag, reason);
                if (decSt != IntReadStatus::Ok)
                    return fail(decSt, reason ? reason : "invalid decimal integer literal");
                if (isNeg)
                    return fail(IntReadStatus::RangeError, "range error: negative decimal literal cannot be read as uint64");
                out = mag;
                return IntReadStatus::Ok;
            }
            if (intOverflow_)
                return fail(IntReadStatus::RangeError, "range error: integer literal overflowed uint64 range");
            if (!std::isfinite(doubleVal_))
                return fail(IntReadStatus::RangeError, "range error: non-finite floating-point value");
            if (std::trunc(doubleVal_) != doubleVal_)
                return fail(IntReadStatus::PrecisionError, "precision error: non-integer floating-point value");
            constexpr double kTwoPow64 = 18446744073709551616.0;
            constexpr double kMaxExactIntDouble = 9007199254740992.0; // 2^53
            if (doubleVal_ < 0.0 || doubleVal_ >= kTwoPow64)
                return fail(IntReadStatus::RangeError, "range error: floating-point value outside uint64 range");
            if (doubleVal_ > kMaxExactIntDouble)
                return fail(IntReadStatus::PrecisionError, "precision error: floating-point value exceeds exact 53-bit integer precision");
            out = static_cast<uint64_t>(doubleVal_);
            return IntReadStatus::Ok;
        }
        if (err)
        {
            err->clear();
            if (fieldName && *fieldName)
            {
                *err += "field '";
                *err += fieldName;
                *err += "': ";
            }
            *err += "type error: expected unsigned integer, got ";
            *err += TypeName(type_);
        }
        return IntReadStatus::TypeError;
    }

    IntReadStatus TryAsInt32(int32_t& out, std::string* err = nullptr, const char* fieldName = nullptr) const
    {
        int64_t v = 0;
        const IntReadStatus st = TryAsInt64(v, err, fieldName);
        if (st != IntReadStatus::Ok)
            return st;
        if (v < (std::numeric_limits<int32_t>::min)() || v > (std::numeric_limits<int32_t>::max)())
        {
            if (err)
            {
                err->clear();
                if (fieldName && *fieldName)
                {
                    *err += "field '";
                    *err += fieldName;
                    *err += "': ";
                }
                *err += "range error: integer outside int32 range";
            }
            return IntReadStatus::RangeError;
        }
        out = static_cast<int32_t>(v);
        return IntReadStatus::Ok;
    }

    IntReadStatus TryAsUInt32(uint32_t& out, std::string* err = nullptr, const char* fieldName = nullptr) const
    {
        uint64_t v = 0;
        const IntReadStatus st = TryAsUInt64(v, err, fieldName);
        if (st != IntReadStatus::Ok)
            return st;
        if (v > (std::numeric_limits<uint32_t>::max)())
        {
            if (err)
            {
                err->clear();
                if (fieldName && *fieldName)
                {
                    *err += "field '";
                    *err += fieldName;
                    *err += "': ";
                }
                *err += "range error: integer outside uint32 range";
            }
            return IntReadStatus::RangeError;
        }
        out = static_cast<uint32_t>(v);
        return IntReadStatus::Ok;
    }

    int64_t AsInt64(int64_t fallback = 0) const noexcept
    {
        int64_t v = fallback;
        return TryAsInt64(v, nullptr, nullptr) == IntReadStatus::Ok ? v : fallback;
    }

    uint64_t AsUInt64(uint64_t fallback = 0) const noexcept
    {
        uint64_t v = fallback;
        return TryAsUInt64(v, nullptr, nullptr) == IntReadStatus::Ok ? v : fallback;
    }

    int32_t AsInt32(int32_t fallback = 0) const noexcept
    {
        int32_t v = fallback;
        return TryAsInt32(v, nullptr, nullptr) == IntReadStatus::Ok ? v : fallback;
    }

    uint32_t AsUInt(uint32_t fallback = 0) const noexcept
    {
        uint32_t v = fallback;
        return TryAsUInt32(v, nullptr, nullptr) == IntReadStatus::Ok ? v : fallback;
    }

    uint32_t AsUInt32(uint32_t fallback = 0) const noexcept
    {
        return AsUInt(fallback);
    }

    double AsDouble(double fallback = 0.0) const noexcept
    {
        if (type_ == Type::Double) return doubleVal_;
        if (type_ == Type::Int) return static_cast<double>(intVal_);
        if (type_ == Type::UInt) return static_cast<double>(uintVal_);
        return fallback;
    }

    const std::string& AsString() const noexcept
    {
        static const std::string kEmpty;
        return type_ == Type::String ? strVal_ : kEmpty;
    }

    // Object accessors
    Node& operator[](const std::string& key)
    {
        if (type_ != Type::Object)
        {
            *this = MakeObject();
        }
        return objVal_[key];
    }

    Node& operator[](const char* key)
    {
        return (*this)[std::string(key ? key : "")];
    }

    const Node* Find(const std::string& key) const noexcept
    {
        if (type_ != Type::Object) return nullptr;
        const auto it = objVal_.find(key);
        return it != objVal_.end() ? &it->second : nullptr;
    }

    const Node* Find(const char* key) const noexcept
    {
        if (!key || type_ != Type::Object) return nullptr;
        const auto it = objVal_.find(key);
        return it != objVal_.end() ? &it->second : nullptr;
    }

    bool HasMember(const std::string& key) const noexcept { return Find(key) != nullptr; }
    bool HasMember(const char* key) const noexcept { return Find(key) != nullptr; }

    uint32_t GetUInt(const char* key, uint32_t fallback = 0) const noexcept
    {
        const Node* v = Find(key);
        return v ? v->AsUInt(fallback) : fallback;
    }

    IntReadStatus TryGetInt32(const char* key, int32_t& out, std::string* err = nullptr) const
    {
        const Node* v = Find(key);
        if (!v)
        {
            if (err)
            {
                *err = "field '";
                *err += (key ? key : "");
                *err += "': missing required field";
            }
            return IntReadStatus::Missing;
        }
        return v->TryAsInt32(out, err, key);
    }

    IntReadStatus TryGetUInt32(const char* key, uint32_t& out, std::string* err = nullptr) const
    {
        const Node* v = Find(key);
        if (!v)
        {
            if (err)
            {
                *err = "field '";
                *err += (key ? key : "");
                *err += "': missing required field";
            }
            return IntReadStatus::Missing;
        }
        return v->TryAsUInt32(out, err, key);
    }

    IntReadStatus TryGetInt(const char* key, int32_t& out, std::string* err = nullptr) const
    {
        return TryGetInt32(key, out, err);
    }

    IntReadStatus TryGetUInt(const char* key, uint32_t& out, std::string* err = nullptr) const
    {
        return TryGetUInt32(key, out, err);
    }

    IntReadStatus TryGetInt64(const char* key, int64_t& out, std::string* err = nullptr) const
    {
        const Node* v = Find(key);
        if (!v)
        {
            if (err)
            {
                *err = "field '";
                *err += (key ? key : "");
                *err += "': missing required field";
            }
            return IntReadStatus::Missing;
        }
        return v->TryAsInt64(out, err, key);
    }

    IntReadStatus TryGetUInt64(const char* key, uint64_t& out, std::string* err = nullptr) const
    {
        const Node* v = Find(key);
        if (!v)
        {
            if (err)
            {
                *err = "field '";
                *err += (key ? key : "");
                *err += "': missing required field";
            }
            return IntReadStatus::Missing;
        }
        return v->TryAsUInt64(out, err, key);
    }

    // Array helpers
    void PushBack(Node v)
    {
        if (type_ != Type::Array)
        {
            *this = MakeArray();
        }
        arrVal_.push_back(std::move(v));
    }

    size_t Size() const noexcept
    {
        if (type_ == Type::Array) return arrVal_.size();
        if (type_ == Type::Object) return objVal_.size();
        return 0;
    }

    bool Empty() const noexcept { return Size() == 0; }

    const std::vector<Node>& ArrayItems() const noexcept { return arrVal_; }
    std::vector<Node>& ArrayItems() noexcept { return arrVal_; }
    const std::map<std::string, Node>& ObjectItems() const noexcept { return objVal_; }
    std::map<std::string, Node>& ObjectItems() noexcept { return objVal_; }

    bool operator==(const Node& o) const noexcept
    {
        if (type_ != o.type_)
        {
            if (IsIntegral() && o.IsIntegral())
            {
                if (type_ == Type::Int && intVal_ < 0) return false;
                if (o.type_ == Type::Int && o.intVal_ < 0) return false;
                return AsUInt64() == o.AsUInt64();
            }
            return false;
        }
        switch (type_)
        {
        case Type::Null:   return true;
        case Type::Bool:   return boolVal_ == o.boolVal_;
        case Type::Int:    return intVal_ == o.intVal_;
        case Type::UInt:   return uintVal_ == o.uintVal_;
        case Type::Double: return doubleVal_ == o.doubleVal_;
        case Type::String: return strVal_ == o.strVal_;
        case Type::Array:  return arrVal_ == o.arrVal_;
        case Type::Object: return objVal_ == o.objVal_;
        }
        return false;
    }

    bool operator!=(const Node& o) const noexcept { return !(*this == o); }

private:
    Type type_ = Type::Null;
    bool boolVal_ = false;
    bool intOverflow_ = false;
    int64_t intVal_ = 0;
    uint64_t uintVal_ = 0;
    double doubleVal_ = 0.0;
    std::string rawNumber_;
    std::string strVal_;
    std::vector<Node> arrVal_;
    std::map<std::string, Node> objVal_;
};

class Parser
{
public:
    explicit Parser(std::string_view input) noexcept : s_(input), pos_(0) {}

    bool Parse(Node& out, std::string* err = nullptr)
    {
        // Strip optional UTF-8 BOM
        if (s_.size() >= 3 &&
            static_cast<unsigned char>(s_[0]) == 0xEFu &&
            static_cast<unsigned char>(s_[1]) == 0xBBu &&
            static_cast<unsigned char>(s_[2]) == 0xBFu)
        {
            pos_ = 3;
        }
        SkipWs();
        if (!ParseValue(out, 0, err))
            return false;
        SkipWs();
        if (pos_ != s_.size())
        {
            SetErr(err, "trailing characters after JSON root");
            return false;
        }
        return true;
    }

private:
    std::string_view s_;
    size_t pos_;

    static void SetErr(std::string* err, const char* msg)
    {
        if (err && err->empty())
            *err = msg;
    }

    void SkipWs() noexcept
    {
        while (pos_ < s_.size())
        {
            const unsigned char c = static_cast<unsigned char>(s_[pos_]);
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
                ++pos_;
            else
                break;
        }
    }

    bool Match(const char* lit) noexcept
    {
        const size_t n = std::strlen(lit);
        if (pos_ + n > s_.size() || std::memcmp(s_.data() + pos_, lit, n) != 0)
            return false;
        pos_ += n;
        return true;
    }

    static bool ParseHex4(const char* p, uint32_t& out) noexcept
    {
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i)
        {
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

    static void AppendUtf8(std::string& out, uint32_t cp)
    {
        if (cp <= 0x7Fu)
        {
            out.push_back(static_cast<char>(cp));
        }
        else if (cp <= 0x7FFu)
        {
            out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
        else if (cp <= 0xFFFFu)
        {
            out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
        else if (cp <= 0x10FFFFu)
        {
            out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }

    bool ParseString(std::string& out, std::string* err)
    {
        if (pos_ >= s_.size() || s_[pos_] != '"')
        {
            SetErr(err, "expected string");
            return false;
        }
        ++pos_;
        out.clear();
        while (pos_ < s_.size())
        {
            const unsigned char c = static_cast<unsigned char>(s_[pos_++]);
            if (c == '"')
                return true;
            if (c < 0x20u)
            {
                SetErr(err, "unescaped control character in string");
                return false;
            }
            if (c == '\\')
            {
                if (pos_ >= s_.size())
                {
                    SetErr(err, "unterminated escape sequence");
                    return false;
                }
                const char esc = s_[pos_++];
                switch (esc)
                {
                case '"':  out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/':  out.push_back('/'); break;
                case 'b':  out.push_back('\b'); break;
                case 'f':  out.push_back('\f'); break;
                case 'n':  out.push_back('\n'); break;
                case 'r':  out.push_back('\r'); break;
                case 't':  out.push_back('\t'); break;
                case 'u':
                {
                    if (pos_ + 4 > s_.size())
                    {
                        SetErr(err, "truncated \\u escape");
                        return false;
                    }
                    uint32_t cp = 0;
                    if (!ParseHex4(s_.data() + pos_, cp))
                    {
                        SetErr(err, "invalid \\u hex escape");
                        return false;
                    }
                    pos_ += 4;
                    if (cp >= 0xDC00u && cp <= 0xDFFFu)
                    {
                        SetErr(err, "unexpected lone low surrogate in \\u escape");
                        return false;
                    }
                    if (cp >= 0xD800u && cp <= 0xDBFFu)
                    {
                        if (pos_ + 6 > s_.size() || s_[pos_] != '\\' || s_[pos_ + 1] != 'u')
                        {
                            SetErr(err, "unpaired high surrogate in \\u escape");
                            return false;
                        }
                        uint32_t low = 0;
                        if (!ParseHex4(s_.data() + pos_ + 2, low))
                        {
                            SetErr(err, "invalid low surrogate \\u hex escape");
                            return false;
                        }
                        if (low < 0xDC00u || low > 0xDFFFu)
                        {
                            SetErr(err, "expected low surrogate after high surrogate");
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
            }
            else if (c < 0x80u)
            {
                out.push_back(static_cast<char>(c));
            }
            else
            {
                // Strict RFC 3629 UTF-8 validation for unescaped multibyte sequences
                if (c >= 0xC2u && c <= 0xDFu)
                {
                    if (pos_ >= s_.size())
                    {
                        SetErr(err, "truncated 2-byte UTF-8 sequence in string");
                        return false;
                    }
                    const unsigned char b1 = static_cast<unsigned char>(s_[pos_]);
                    if (b1 < 0x80u || b1 > 0xBFu)
                    {
                        SetErr(err, "invalid 2-byte UTF-8 sequence in string");
                        return false;
                    }
                    ++pos_;
                    out.push_back(static_cast<char>(c));
                    out.push_back(static_cast<char>(b1));
                }
                else if (c >= 0xE0u && c <= 0xEFu)
                {
                    if (pos_ + 1 >= s_.size())
                    {
                        SetErr(err, "truncated 3-byte UTF-8 sequence in string");
                        return false;
                    }
                    const unsigned char b1 = static_cast<unsigned char>(s_[pos_]);
                    const unsigned char b2 = static_cast<unsigned char>(s_[pos_ + 1]);
                    const unsigned char b1Min = (c == 0xE0u) ? 0xA0u : 0x80u;
                    const unsigned char b1Max = (c == 0xEDu) ? 0x9Fu : 0xBFu; // rejects UTF-8 surrogates U+D800..U+DFFF
                    if (b1 < b1Min || b1 > b1Max || b2 < 0x80u || b2 > 0xBFu)
                    {
                        SetErr(err, "invalid 3-byte UTF-8 sequence in string");
                        return false;
                    }
                    pos_ += 2;
                    out.push_back(static_cast<char>(c));
                    out.push_back(static_cast<char>(b1));
                    out.push_back(static_cast<char>(b2));
                }
                else if (c >= 0xF0u && c <= 0xF4u)
                {
                    if (pos_ + 2 >= s_.size())
                    {
                        SetErr(err, "truncated 4-byte UTF-8 sequence in string");
                        return false;
                    }
                    const unsigned char b1 = static_cast<unsigned char>(s_[pos_]);
                    const unsigned char b2 = static_cast<unsigned char>(s_[pos_ + 1]);
                    const unsigned char b3 = static_cast<unsigned char>(s_[pos_ + 2]);
                    const unsigned char b1Min = (c == 0xF0u) ? 0x90u : 0x80u;
                    const unsigned char b1Max = (c == 0xF4u) ? 0x8Fu : 0xBFu; // rejects > U+10FFFF
                    if (b1 < b1Min || b1 > b1Max || b2 < 0x80u || b2 > 0xBFu || b3 < 0x80u || b3 > 0xBFu)
                    {
                        SetErr(err, "invalid 4-byte UTF-8 sequence in string");
                        return false;
                    }
                    pos_ += 3;
                    out.push_back(static_cast<char>(c));
                    out.push_back(static_cast<char>(b1));
                    out.push_back(static_cast<char>(b2));
                    out.push_back(static_cast<char>(b3));
                }
                else
                {
                    SetErr(err, "invalid UTF-8 lead byte in string");
                    return false;
                }
            }
        }
        SetErr(err, "unterminated string");
        return false;
    }

    bool ParseNumber(Node& out, std::string* err)
    {
        const size_t start = pos_;
        const bool isNeg = (pos_ < s_.size() && s_[pos_] == '-');
        if (isNeg) ++pos_;
        if (pos_ >= s_.size())
        {
            SetErr(err, "invalid number");
            return false;
        }
        if (s_[pos_] == '0')
        {
            ++pos_;
        }
        else if (s_[pos_] >= '1' && s_[pos_] <= '9')
        {
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9')
                ++pos_;
        }
        else
        {
            SetErr(err, "invalid number digits");
            return false;
        }
        bool isFloat = false;
        if (pos_ < s_.size() && s_[pos_] == '.')
        {
            isFloat = true;
            ++pos_;
            if (pos_ >= s_.size() || s_[pos_] < '0' || s_[pos_] > '9')
            {
                SetErr(err, "invalid fractional number");
                return false;
            }
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9')
                ++pos_;
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E'))
        {
            isFloat = true;
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-'))
                ++pos_;
            if (pos_ >= s_.size() || s_[pos_] < '0' || s_[pos_] > '9')
            {
                SetErr(err, "invalid exponent");
                return false;
            }
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9')
                ++pos_;
        }
        const char* const tokBegin = s_.data() + start;
        const char* const tokEnd = s_.data() + pos_;
        bool integerLiteralOverflowed = false;
        if (!isFloat)
        {
            if (!isNeg)
            {
                uint64_t uv = 0;
                const auto res = std::from_chars(tokBegin, tokEnd, uv, 10);
                if (res.ec == std::errc{} && res.ptr == tokEnd)
                {
                    out = Node(uv);
                    return true;
                }
                integerLiteralOverflowed = true;
            }
            else
            {
                int64_t iv = 0;
                const auto res = std::from_chars(tokBegin, tokEnd, iv, 10);
                if (res.ec == std::errc{} && res.ptr == tokEnd)
                {
                    out = Node(iv);
                    return true;
                }
                integerLiteralOverflowed = true;
            }
        }
        double dv = 0.0;
        const auto dRes = std::from_chars(tokBegin, tokEnd, dv);
        if (dRes.ec != std::errc{} || dRes.ptr != tokEnd || !std::isfinite(dv))
        {
            SetErr(err, "number out of range");
            return false;
        }
        out = Node::MakeParsedDouble(dv, std::string(tokBegin, tokEnd), integerLiteralOverflowed);
        return true;
    }

    bool ParseValue(Node& out, int depth, std::string* err)
    {
        if (depth > 64)
        {
            SetErr(err, "JSON nesting too deep");
            return false;
        }
        SkipWs();
        if (pos_ >= s_.size())
        {
            SetErr(err, "unexpected end of JSON");
            return false;
        }
        const char c = s_[pos_];
        if (c == '"')
        {
            std::string str;
            if (!ParseString(str, err)) return false;
            out = Node(std::move(str));
            return true;
        }
        if (c == '{')
        {
            ++pos_;
            out = Node::MakeObject();
            SkipWs();
            if (pos_ < s_.size() && s_[pos_] == '}')
            {
                ++pos_;
                return true;
            }
            while (true)
            {
                SkipWs();
                std::string key;
                if (!ParseString(key, err)) return false;
                SkipWs();
                if (pos_ >= s_.size() || s_[pos_] != ':')
                {
                    SetErr(err, "expected ':' in object");
                    return false;
                }
                ++pos_;
                Node val;
                if (!ParseValue(val, depth + 1, err)) return false;
                out[key] = std::move(val);
                SkipWs();
                if (pos_ >= s_.size())
                {
                    SetErr(err, "unterminated object");
                    return false;
                }
                if (s_[pos_] == '}')
                {
                    ++pos_;
                    return true;
                }
                if (s_[pos_] != ',')
                {
                    SetErr(err, "expected ',' or '}' in object");
                    return false;
                }
                ++pos_;
            }
        }
        if (c == '[')
        {
            ++pos_;
            out = Node::MakeArray();
            SkipWs();
            if (pos_ < s_.size() && s_[pos_] == ']')
            {
                ++pos_;
                return true;
            }
            while (true)
            {
                Node elem;
                if (!ParseValue(elem, depth + 1, err)) return false;
                out.PushBack(std::move(elem));
                SkipWs();
                if (pos_ >= s_.size())
                {
                    SetErr(err, "unterminated array");
                    return false;
                }
                if (s_[pos_] == ']')
                {
                    ++pos_;
                    return true;
                }
                if (s_[pos_] != ',')
                {
                    SetErr(err, "expected ',' or ']' in array");
                    return false;
                }
                ++pos_;
            }
        }
        if (c == 't' && Match("true"))
        {
            out = Node(true);
            return true;
        }
        if (c == 'f' && Match("false"))
        {
            out = Node(false);
            return true;
        }
        if (c == 'n' && Match("null"))
        {
            out = Node(nullptr);
            return true;
        }
        if (c == '-' || (c >= '0' && c <= '9'))
        {
            return ParseNumber(out, err);
        }
        SetErr(err, "unexpected token in JSON");
        return false;
    }
};

inline bool Parse(std::string_view text, Node& out, std::string* err = nullptr)
{
    Parser p(text);
    return p.Parse(out, err);
}

inline void EscapeString(std::string& out, const std::string& s)
{
    out.push_back('"');
    for (unsigned char c : s)
    {
        switch (c)
        {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b";  break;
        case '\f': out += "\\f";  break;
        case '\n': out += "\\n";  break;
        case '\r': out += "\\r";  break;
        case '\t': out += "\\t";  break;
        default:
            if (c < 0x20u)
            {
                static constexpr char kHex[] = "0123456789abcdef";
                char buf[7] = {'\\', 'u', '0', '0', kHex[(c >> 4) & 0xFu], kHex[c & 0xFu], '\0'};
                out.append(buf, 6);
            }
            else
            {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    out.push_back('"');
}

inline void SerializeImpl(std::string& out, const Node& v, bool pretty, int indent)
{
    auto writeIndent = [&](int n) {
        if (pretty) out.append(static_cast<size_t>(n * 2), ' ');
    };
    switch (v.GetType())
    {
    case Node::Type::Null:
        out += "null";
        break;
    case Node::Type::Bool:
        out += v.AsBool() ? "true" : "false";
        break;
    case Node::Type::Int:
    {
        char buf[32]{};
        const auto res = std::to_chars(buf, buf + sizeof(buf), v.RawInt64(), 10);
        if (res.ec == std::errc{})
            out.append(buf, static_cast<size_t>(res.ptr - buf));
        break;
    }
    case Node::Type::UInt:
    {
        char buf[32]{};
        const auto res = std::to_chars(buf, buf + sizeof(buf), v.RawUInt64(), 10);
        if (res.ec == std::errc{})
            out.append(buf, static_cast<size_t>(res.ptr - buf));
        break;
    }
    case Node::Type::Double:
    {
        const double d = v.AsDouble();
        if (!std::isfinite(d))
        {
            out += "null";
        }
        else
        {
            char buf[64]{};
            const auto res = std::to_chars(buf, buf + sizeof(buf), d);
            if (res.ec == std::errc{})
                out.append(buf, static_cast<size_t>(res.ptr - buf));
            else
                out += "null";
        }
        break;
    }
    case Node::Type::String:
        EscapeString(out, v.AsString());
        break;
    case Node::Type::Array:
    {
        const auto& items = v.ArrayItems();
        if (items.empty())
        {
            out += "[]";
            break;
        }
        out.push_back('[');
        if (pretty) out.push_back('\n');
        for (size_t i = 0; i < items.size(); ++i)
        {
            writeIndent(indent + 1);
            SerializeImpl(out, items[i], pretty, indent + 1);
            if (i + 1 < items.size()) out.push_back(',');
            if (pretty) out.push_back('\n');
        }
        writeIndent(indent);
        out.push_back(']');
        break;
    }
    case Node::Type::Object:
    {
        const auto& items = v.ObjectItems();
        if (items.empty())
        {
            out += "{}";
            break;
        }
        out.push_back('{');
        if (pretty) out.push_back('\n');
        size_t i = 0;
        for (const auto& kv : items)
        {
            writeIndent(indent + 1);
            EscapeString(out, kv.first);
            out += pretty ? ": " : ":";
            SerializeImpl(out, kv.second, pretty, indent + 1);
            if (++i < items.size()) out.push_back(',');
            if (pretty) out.push_back('\n');
        }
        writeIndent(indent);
        out.push_back('}');
        break;
    }
    }
}

inline std::string Serialize(const Node& v, bool pretty = true)
{
    std::string out;
    SerializeImpl(out, v, pretty, 0);
    return out;
}

} // namespace CustomAdjJson
