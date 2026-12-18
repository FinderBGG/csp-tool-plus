#pragma once
/*
 * CustomAdjJson.h — Self-Authored Lightweight Zero-Dependency JSON DOM / Parser / Serializer
 *
 * Clean-room replacement for JsonCpp in CustomAdjustmentLayerLocator (same design family
 * as HostProfileV2Loader.h). Zero external dependencies; strict RFC 8259 parser with
 * deterministic serialization and depth/malformed-input guards.
 */

#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace CustomAdjJson
{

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

    int64_t AsInt64(int64_t fallback = 0) const noexcept
    {
        if (type_ == Type::Int) return intVal_;
        if (type_ == Type::UInt) return static_cast<int64_t>(uintVal_);
        if (type_ == Type::Double && std::isfinite(doubleVal_)) return static_cast<int64_t>(doubleVal_);
        return fallback;
    }

    uint64_t AsUInt64(uint64_t fallback = 0) const noexcept
    {
        if (type_ == Type::UInt) return uintVal_;
        if (type_ == Type::Int && intVal_ >= 0) return static_cast<uint64_t>(intVal_);
        if (type_ == Type::Double && std::isfinite(doubleVal_) && doubleVal_ >= 0.0)
            return static_cast<uint64_t>(doubleVal_);
        return fallback;
    }

    uint32_t AsUInt(uint32_t fallback = 0) const noexcept
    {
        const uint64_t v = AsUInt64(fallback);
        return v <= 0xFFFFFFFFull ? static_cast<uint32_t>(v) : fallback;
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
    int64_t intVal_ = 0;
    uint64_t uintVal_ = 0;
    double doubleVal_ = 0.0;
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
                    if (cp >= 0xD800u && cp <= 0xDBFFu)
                    {
                        if (pos_ + 6 <= s_.size() && s_[pos_] == '\\' && s_[pos_ + 1] == 'u')
                        {
                            uint32_t low = 0;
                            if (ParseHex4(s_.data() + pos_ + 2, low) && low >= 0xDC00u && low <= 0xDFFFu)
                            {
                                pos_ += 6;
                                cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                            }
                        }
                    }
                    AppendUtf8(out, cp);
                    break;
                }
                default:
                    SetErr(err, "invalid escape sequence");
                    return false;
                }
            }
            else
            {
                out.push_back(static_cast<char>(c));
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
        const std::string token(s_.substr(start, pos_ - start));
        char* endPtr = nullptr;
        if (!isFloat)
        {
            if (!isNeg)
            {
                errno = 0;
                const unsigned long long uv = std::strtoull(token.c_str(), &endPtr, 10);
                if (errno == 0 && endPtr && *endPtr == '\0')
                {
                    out = Node(static_cast<uint64_t>(uv));
                    return true;
                }
            }
            else
            {
                errno = 0;
                const long long iv = std::strtoll(token.c_str(), &endPtr, 10);
                if (errno == 0 && endPtr && *endPtr == '\0')
                {
                    out = Node(static_cast<int64_t>(iv));
                    return true;
                }
            }
        }
        errno = 0;
        const double dv = std::strtod(token.c_str(), &endPtr);
        if (errno != 0 || !endPtr || *endPtr != '\0' || !std::isfinite(dv))
        {
            SetErr(err, "number out of range");
            return false;
        }
        out = Node(dv);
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
                char buf[8]{};
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                out += buf;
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
        out += std::to_string(v.AsInt64());
        break;
    case Node::Type::UInt:
        out += std::to_string(v.AsUInt64());
        break;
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
            std::snprintf(buf, sizeof(buf), "%.17g", d);
            out += buf;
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
