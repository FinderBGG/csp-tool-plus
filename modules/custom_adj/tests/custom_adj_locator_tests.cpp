#include "../CustomAdjJson.h"
#include "../CustomAdjustmentLayer.h"
#include "../NativeCode.h"

#include <Windows.h>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

namespace
{
int gChecksExecuted = 0;
int gFailures = 0;

void Check(bool cond, const char* expr, int line)
{
    ++gChecksExecuted;
    if (!cond)
    {
        std::printf("[FAIL] line %d: %s\n", line, expr);
        ++gFailures;
    }
}

#define EXPECT(cond) Check((cond), #cond, __LINE__)

void WriteBytes(std::vector<uint8_t>& buf, uint32_t off, const std::vector<uint8_t>& bytes)
{
    std::memcpy(buf.data() + off, bytes.data(), bytes.size());
}

void WriteRel32(std::vector<uint8_t>& buf, uint32_t insnRva, uint32_t dispOff, uint32_t insnLen, uint32_t targetRva)
{
    const int32_t disp = static_cast<int32_t>(static_cast<int64_t>(targetRva) - static_cast<int64_t>(insnRva + insnLen));
    std::memcpy(buf.data() + insnRva + dispOff, &disp, sizeof(disp));
}

void TestJsonRoundtripAndTypes()
{
    using namespace CustomAdjJson;

    Node root = Node::MakeObject();
    root["nullVal"] = Node(nullptr);
    root["boolTrue"] = Node(true);
    root["boolFalse"] = Node(false);
    root["negInt"] = Node(int64_t(-42));
    root["uint32Max"] = Node(uint32_t(0xFFFFFFFFu));
    root["rvaSample"] = Node(uint32_t(0x26107C0u));
    root["doubleVal"] = Node(3.25);
    root["escaped"] = Node("line1\nline2\t\"quoted\"\\slash\b\f\r");
    root["ctrlChar"] = Node(std::string("a\x01""b", 3));
    root["utf8"] = Node("OKLab \xE6\x9B\xB2\xE7\xBA\xBF \xF0\x9F\x8E\xA8");

    Node arr = Node::MakeArray();
    arr.PushBack(Node(uint32_t(1)));
    arr.PushBack(Node("two"));
    arr.PushBack(Node(false));
    arr.PushBack(Node::MakeArray());
    arr.PushBack(Node::MakeObject());
    root["arr"] = arr;

    Node nested = Node::MakeObject();
    nested["inner"] = Node(uint32_t(0x12345678u));
    root["nested"] = nested;

    const std::string pretty = Serialize(root, true);
    const std::string compact = Serialize(root, false);
    EXPECT(!pretty.empty());
    EXPECT(!compact.empty());

    Node parsedPretty;
    std::string errPretty;
    EXPECT(Parse(pretty, parsedPretty, &errPretty));
    EXPECT(errPretty.empty());
    EXPECT(parsedPretty == root);

    Node parsedCompact;
    std::string errCompact;
    EXPECT(Parse(compact, parsedCompact, &errCompact));
    EXPECT(errCompact.empty());
    EXPECT(parsedCompact == root);

    // UTF-8 BOM + unicode surrogate pair escape test
    const std::string bomJson = "\xEF\xBB\xBF{\"emoji\":\"\\uD83C\\uDFA8\",\"ascii\":\"\\u0041\",\"num\":12345}";
    Node parsedBom;
    std::string errBom;
    EXPECT(Parse(bomJson, parsedBom, &errBom));
    EXPECT(parsedBom["emoji"].AsString() == "\xF0\x9F\x8E\xA8");
    EXPECT(parsedBom["ascii"].AsString() == "A");
    EXPECT(parsedBom.GetUInt("num") == 12345u);
    EXPECT(parsedBom.GetUInt("missing", 777u) == 777u);
    EXPECT(parsedBom.HasMember("num"));
    EXPECT(!parsedBom.HasMember("nope"));

    // Int/UInt cross-type equality for non-negative integers
    Node a(int64_t(100));
    Node b(uint32_t(100u));
    Node c(int64_t(-1));
    EXPECT(a == b);
    EXPECT(a != c);
}

void TestJsonMalformedTolerance()
{
    using namespace CustomAdjJson;
    const char* badInputs[] = {
        "",
        "   ",
        "{",
        "[1, 2,]",
        "{\"a\": }",
        "{\"a\": 1} trailing",
        "\"unterminated",
        "\"bad\\xescape\"",
        "\"bad\\u123\"",
        "\"bad\\uZZZZ\"",
        "\"raw\nnewline\"",
        "01",
        "-",
        "1.",
        "1e",
        "tru",
        "fals",
        "nul",
        "{\"a\":1 \"b\":2}",
        "[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[0]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]"
    };
    for (const char* bad : badInputs)
    {
        Node out;
        std::string err;
        const bool ok = Parse(bad, out, &err);
        EXPECT(!ok);
        EXPECT(!err.empty());
    }
}

void TestJsonLocaleIndependence()
{
    using namespace CustomAdjJson;

    struct LocaleRestoreGuard
    {
        std::string saved;
        LocaleRestoreGuard()
        {
            const char* cur = std::setlocale(LC_NUMERIC, nullptr);
            saved = cur ? cur : "C";
        }
        ~LocaleRestoreGuard()
        {
            std::setlocale(LC_NUMERIC, saved.c_str());
        }
    } restoreGuard;

    const char* locales[] = {"C", "de-DE", "zh-CN"};
    bool testedDe = false;
    for (const char* loc : locales)
    {
        const char* active = std::setlocale(LC_NUMERIC, loc);
        if (!active)
        {
            std::printf("[INFO] R06 locale '%s' unavailable on host; skipping.\n", loc);
            continue;
        }
        const std::string beforeLoc = active;
        if (std::strcmp(loc, "de-DE") == 0)
            testedDe = true;

        // Serialize decimals must ALWAYS use ASCII '.', never ','
        EXPECT(Serialize(Node(1.5), false) == "1.5");
        EXPECT(Serialize(Node(-0.25), false) == "-0.25");
        EXPECT(Serialize(Node(0.0), false) == "0");

        // Parse & roundtrip positive/negative integers, decimals, scientific notation
        const char* jsonSample =
            "{\"posInt\":42,\"negInt\":-9223372036854775807,\"u64Max\":18446744073709551615,"
            "\"decPos\":1.5,\"decNeg\":-3.25,\"sciPos\":1.25e+10,\"sciNeg\":-2.5E-4}";
        Node parsed;
        std::string err;
        EXPECT(Parse(jsonSample, parsed, &err));
        EXPECT(err.empty());
        EXPECT(parsed["posInt"].AsInt64() == 42);
        EXPECT(parsed["negInt"].AsInt64() == -9223372036854775807LL);
        EXPECT(parsed["u64Max"].AsUInt64() == 18446744073709551615ULL);
        EXPECT(std::fabs(parsed["decPos"].AsDouble() - 1.5) < 1e-12);
        EXPECT(std::fabs(parsed["decNeg"].AsDouble() - (-3.25)) < 1e-12);
        EXPECT(std::fabs(parsed["sciPos"].AsDouble() - 1.25e10) < 1e-2);
        EXPECT(std::fabs(parsed["sciNeg"].AsDouble() - (-2.5e-4)) < 1e-12);

        const std::string ser = Serialize(parsed, false);
        EXPECT(ser.find("1,5") == std::string::npos);
        EXPECT(ser.find("1.5") != std::string::npos);

        Node reparsed;
        EXPECT(Parse(ser, reparsed, &err));
        EXPECT(reparsed == parsed);

        // Must NOT mutate global LC_NUMERIC
        const char* afterLoc = std::setlocale(LC_NUMERIC, nullptr);
        EXPECT(afterLoc != nullptr && beforeLoc == afterLoc);
    }
    EXPECT(testedDe);
    std::printf("[INFO] R06 locale-independence verified across C / de-DE / zh-CN (0 global locale mutation).\n");
}

void TestJsonSurrogatesAndUtf8Validation()
{
    using namespace CustomAdjJson;

    auto isValidWindowsUtf8 = [](const std::string& s) -> bool {
        if (s.empty()) return true;
        return ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
            s.data(), static_cast<int>(s.size()), nullptr, 0) != 0;
    };

    // Valid supplementary-plane surrogate pairs & valid raw UTF-8 (2/3/4-byte)
    {
        Node n;
        std::string err;
        EXPECT(Parse("\"\\uD83C\\uDFA8\"", n, &err)); // U+1F3A8
        EXPECT(n.AsString() == "\xF0\x9F\x8E\xA8");
        EXPECT(isValidWindowsUtf8(n.AsString()));

        EXPECT(Parse("\"\\uD800\\uDC00\"", n, &err)); // U+10000 (lowest supplementary)
        EXPECT(n.AsString() == "\xF0\x90\x80\x80");
        EXPECT(isValidWindowsUtf8(n.AsString()));

        EXPECT(Parse("\"\\uDBFF\\uDFFF\"", n, &err)); // U+10FFFF (highest valid Unicode)
        EXPECT(n.AsString() == "\xF4\x8F\xBF\xBF");
        EXPECT(isValidWindowsUtf8(n.AsString()));

        EXPECT(Parse("\"caf\xC3\xA9 \xE4\xB8\xAD\xE6\x96\x87 \xF0\x9F\x8E\xA8\"", n, &err));
        EXPECT(isValidWindowsUtf8(n.AsString()));
    }

    // Invalid surrogate escapes MUST be rejected
    const char* badSurrogates[] = {
        "\"\\uD800\"",           // lone high surrogate
        "\"\\uDBFF\"",           // lone high surrogate (upper bound)
        "\"\\uD800A\"",          // high surrogate followed by ASCII
        "\"\\uD800\\u0041\"",    // high surrogate followed by BMP escape
        "\"\\uD800\\uD800\"",    // high surrogate followed by high surrogate
        "\"\\uDC00\"",           // lone low surrogate
        "\"\\uDFFF\"",           // lone low surrogate (upper bound)
        "\"\\uDC00\\uD800\"",    // reversed surrogate pair
        "\"\\uD83C\\uDF\"",      // truncated low surrogate
        "\"\\uD83C\\\"",         // truncated escape after high surrogate
        "\"\\uD83C\\uZZZZ\"",    // invalid hex in low surrogate
    };
    for (const char* bad : badSurrogates)
    {
        Node n;
        std::string err;
        EXPECT(!Parse(bad, n, &err));
        EXPECT(!err.empty());
    }

    // Invalid raw unescaped UTF-8 byte sequences MUST be rejected
    const std::string badRawUtf8[] = {
        std::string("\"\x80\""),                  // stray continuation byte
        std::string("\"\xC0\xAF\""),              // overlong 2-byte '/'
        std::string("\"\xC1\x80\""),              // overlong 2-byte
        std::string("\"\xC2\""),                  // truncated 2-byte before closing quote
        std::string("\"\xE0\x80\xAF\""),          // overlong 3-byte
        std::string("\"\xED\xA0\x80\""),          // raw UTF-8 encoded U+D800 high surrogate
        std::string("\"\xED\xBF\xBF\""),          // raw UTF-8 encoded U+DFFF low surrogate
        std::string("\"\xE4\xB8\""),              // truncated 3-byte
        std::string("\"\xF0\x80\x80\xAF\""),      // overlong 4-byte
        std::string("\"\xF4\x90\x80\x80\""),      // > U+10FFFF
        std::string("\"\xF5\x80\x80\x80\""),      // invalid lead byte 0xF5
        std::string("\"\xFF\""),                  // invalid lead byte 0xFF
        std::string("\"\xF0\x9F\x8E\""),          // truncated 4-byte
    };
    for (const auto& bad : badRawUtf8)
    {
        Node n;
        std::string err;
        EXPECT(!Parse(bad, n, &err));
        EXPECT(!err.empty());
    }
    std::printf("[INFO] R07 strict UTF-16 surrogate pairs & raw UTF-8 validation verified.\n");
}

void TestJsonStrictIntegerBounds()
{
    using namespace CustomAdjJson;

    auto parseNode = [](const char* text) -> Node {
        Node n;
        std::string err;
        EXPECT(Parse(text, n, &err));
        return n;
    };

    // int32 bounds & +/- 1
    {
        int32_t v = 0;
        std::string err;
        EXPECT(parseNode("-2147483648").TryAsInt32(v, &err) == IntReadStatus::Ok && v == (std::numeric_limits<int32_t>::min)());
        EXPECT(parseNode("2147483647").TryAsInt32(v, &err) == IntReadStatus::Ok && v == (std::numeric_limits<int32_t>::max)());
        EXPECT(parseNode("-2147483649").TryAsInt32(v, &err) == IntReadStatus::RangeError && !err.empty());
        EXPECT(parseNode("2147483648").TryAsInt32(v, &err) == IntReadStatus::RangeError && !err.empty());
    }

    // uint32 bounds & +/- 1
    {
        uint32_t v = 0;
        std::string err;
        EXPECT(parseNode("0").TryAsUInt32(v, &err) == IntReadStatus::Ok && v == 0u);
        EXPECT(parseNode("4294967295").TryAsUInt32(v, &err) == IntReadStatus::Ok && v == 0xFFFFFFFFu);
        EXPECT(parseNode("-1").TryAsUInt32(v, &err) == IntReadStatus::RangeError && !err.empty());
        EXPECT(parseNode("4294967296").TryAsUInt32(v, &err) == IntReadStatus::RangeError && !err.empty());
    }

    // int64 bounds & +/- 1 (including unsigned->signed overflow & literal overflow)
    {
        int64_t v = 0;
        std::string err;
        EXPECT(parseNode("-9223372036854775808").TryAsInt64(v, &err) == IntReadStatus::Ok &&
            v == (std::numeric_limits<int64_t>::min)());
        EXPECT(parseNode("9223372036854775807").TryAsInt64(v, &err) == IntReadStatus::Ok &&
            v == (std::numeric_limits<int64_t>::max)());
        EXPECT(parseNode("-9223372036854775809").TryAsInt64(v, &err) == IntReadStatus::RangeError && !err.empty());
        EXPECT(parseNode("9223372036854775808").TryAsInt64(v, &err) == IntReadStatus::RangeError && !err.empty());
        EXPECT(parseNode("18446744073709551615").TryAsInt64(v, &err) == IntReadStatus::RangeError && !err.empty());
        // Fallback getter must NOT wrap UINT64_MAX to -1
        EXPECT(parseNode("18446744073709551615").AsInt64(-777) == -777);
    }

    // uint64 bounds & +/- 1
    {
        uint64_t v = 0;
        std::string err;
        EXPECT(parseNode("0").TryAsUInt64(v, &err) == IntReadStatus::Ok && v == 0ull);
        EXPECT(parseNode("18446744073709551615").TryAsUInt64(v, &err) == IntReadStatus::Ok &&
            v == (std::numeric_limits<uint64_t>::max)());
        EXPECT(parseNode("-1").TryAsUInt64(v, &err) == IntReadStatus::RangeError && !err.empty());
        EXPECT(parseNode("18446744073709551616").TryAsUInt64(v, &err) == IntReadStatus::RangeError && !err.empty());
        EXPECT(parseNode("18446744073709551616").AsUInt64(888u) == 888u);
    }

    // Non-integer doubles (1.5), exact integer doubles (1e5), large exponents (1e16, 1e20, 1e300, 1e400)
    {
        int32_t i32 = 0;
        uint32_t u32 = 0;
        int64_t i64 = 0;
        uint64_t u64 = 0;
        std::string err;

        const Node frac = parseNode("1.5");
        EXPECT(frac.TryAsInt32(i32, &err) == IntReadStatus::PrecisionError);
        EXPECT(frac.TryAsUInt32(u32, &err) == IntReadStatus::PrecisionError);
        EXPECT(frac.TryAsInt64(i64, &err) == IntReadStatus::PrecisionError);
        EXPECT(frac.TryAsUInt64(u64, &err) == IntReadStatus::PrecisionError);
        EXPECT(frac.AsInt64(-555) == -555);
        EXPECT(frac.AsUInt64(555u) == 555u);
        EXPECT(frac.AsUInt(555u) == 555u);

        const Node exactExp = parseNode("1e5");
        EXPECT(exactExp.TryAsInt32(i32, &err) == IntReadStatus::Ok && i32 == 100000);
        EXPECT(exactExp.TryAsUInt32(u32, &err) == IntReadStatus::Ok && u32 == 100000u);
        EXPECT(exactExp.TryAsInt64(i64, &err) == IntReadStatus::Ok && i64 == 100000);
        EXPECT(exactExp.TryAsUInt64(u64, &err) == IntReadStatus::Ok && u64 == 100000ull);

        // Exact decimal-to-integer contract: JSON literals with exact integer mathematical values
        const Node decOne = parseNode("1.0");
        EXPECT(decOne.TryAsInt32(i32, &err) == IntReadStatus::Ok && i32 == 1);
        EXPECT(decOne.TryAsUInt32(u32, &err) == IntReadStatus::Ok && u32 == 1u);
        EXPECT(decOne.AsInt32(-9) == 1 && decOne.AsUInt32(9u) == 1u);

        const Node negZero = parseNode("-0.0");
        EXPECT(negZero.TryAsInt32(i32, &err) == IntReadStatus::Ok && i32 == 0);
        EXPECT(negZero.TryAsUInt32(u32, &err) == IntReadStatus::Ok && u32 == 0u);
        EXPECT(negZero.TryAsUInt64(u64, &err) == IntReadStatus::Ok && u64 == 0ull);

        const Node expZero = parseNode("1e0");
        EXPECT(expZero.TryAsInt32(i32, &err) == IntReadStatus::Ok && i32 == 1);
        const Node expTwo = parseNode("1e2");
        EXPECT(expTwo.TryAsInt32(i32, &err) == IntReadStatus::Ok && i32 == 100);
        EXPECT(expTwo.TryAsUInt32(u32, &err) == IntReadStatus::Ok && u32 == 100u);
        const Node fracExpExact = parseNode("1.5e2");
        EXPECT(fracExpExact.TryAsInt32(i32, &err) == IntReadStatus::Ok && i32 == 150);
        const Node negExpExact = parseNode("1500e-2");
        EXPECT(negExpExact.TryAsInt32(i32, &err) == IntReadStatus::Ok && i32 == 15);
        const Node negExpFrac = parseNode("1501e-2");
        EXPECT(negExpFrac.TryAsInt32(i32, &err) == IntReadStatus::PrecisionError);

        // Exact 64-bit decimal boundaries via raw lexeme (no double rounding loss)
        const Node exactI64MaxDot0 = parseNode("9223372036854775807.0");
        EXPECT(exactI64MaxDot0.TryAsInt64(i64, &err) == IntReadStatus::Ok && i64 == (std::numeric_limits<int64_t>::max)());
        const Node exactI64MinDot0 = parseNode("-9223372036854775808.0");
        EXPECT(exactI64MinDot0.TryAsInt64(i64, &err) == IntReadStatus::Ok && i64 == (std::numeric_limits<int64_t>::min)());
        const Node exactU64MaxDot0 = parseNode("18446744073709551615.0");
        EXPECT(exactU64MaxDot0.TryAsUInt64(u64, &err) == IntReadStatus::Ok && u64 == (std::numeric_limits<uint64_t>::max)());
        EXPECT(exactU64MaxDot0.TryAsInt64(i64, &err) == IntReadStatus::RangeError);
        const Node overU64Dot0 = parseNode("18446744073709551616.0");
        EXPECT(overU64Dot0.TryAsUInt64(u64, &err) == IntReadStatus::RangeError);

        // JSON "1e16" is mathematically exact 10^16 in int64/uint64 (out of range for 32-bit),
        // whereas programmatic C++ Node(double(1e16)) without raw lexeme must fail 53-bit precision guard.
        const Node jsonExp16 = parseNode("1e16");
        EXPECT(jsonExp16.TryAsInt32(i32, &err) == IntReadStatus::RangeError);
        EXPECT(jsonExp16.TryAsUInt32(u32, &err) == IntReadStatus::RangeError);
        EXPECT(jsonExp16.TryAsInt64(i64, &err) == IntReadStatus::Ok && i64 == 10000000000000000LL);
        EXPECT(jsonExp16.TryAsUInt64(u64, &err) == IntReadStatus::Ok && u64 == 10000000000000000ULL);
        const Node rawDouble1e16(1e16);
        EXPECT(rawDouble1e16.TryAsInt64(i64, &err) == IntReadStatus::PrecisionError);
        EXPECT(rawDouble1e16.TryAsUInt64(u64, &err) == IntReadStatus::PrecisionError);

        // R08 Round-2 counterexamples: tiny non-zero fractional tails swallowed by IEEE-754 double rounding
        const char* const tinyTailCounterexamples[] = {
            "1.0000000000000001",
            "2147483647.00000001",
            "-2147483648.00000001",
            "4294967295.00000001",
            "9223372036854775807.0000000001",
            "1.0000000000000001e2",
            "0.00000000000000000001",
            "1e-1",
            "1e-300",
        };
        for (const char* lit : tinyTailCounterexamples)
        {
            const Node n = parseNode(lit);
            EXPECT(n.RawNumberLexeme() == lit);
            EXPECT(n.TryAsInt32(i32, &err) == IntReadStatus::PrecisionError);
            EXPECT(n.TryAsUInt32(u32, &err) == IntReadStatus::PrecisionError);
            EXPECT(n.TryAsInt64(i64, &err) == IntReadStatus::PrecisionError);
            EXPECT(n.TryAsUInt64(u64, &err) == IntReadStatus::PrecisionError);
            EXPECT(n.AsInt32(-777) == -777);
            EXPECT(n.AsUInt(777u) == 777u);
            EXPECT(n.AsUInt32(777u) == 777u);
            EXPECT(n.AsInt64(-777) == -777);
            EXPECT(n.AsUInt64(777ull) == 777ull);
        }

        const Node hugeExp = parseNode("1e20");
        EXPECT(hugeExp.TryAsInt32(i32, &err) == IntReadStatus::RangeError);
        EXPECT(hugeExp.TryAsUInt32(u32, &err) == IntReadStatus::RangeError);
        EXPECT(hugeExp.TryAsInt64(i64, &err) == IntReadStatus::RangeError);
        EXPECT(hugeExp.TryAsUInt64(u64, &err) == IntReadStatus::RangeError);
        EXPECT(hugeExp.AsUInt64(999u) == 999u);

        const Node exp100 = parseNode("1e100");
        EXPECT(exp100.TryAsInt32(i32, &err) == IntReadStatus::RangeError);
        EXPECT(exp100.TryAsUInt32(u32, &err) == IntReadStatus::RangeError);
        EXPECT(exp100.TryAsInt64(i64, &err) == IntReadStatus::RangeError);
        EXPECT(exp100.TryAsUInt64(u64, &err) == IntReadStatus::RangeError);

        const Node negHugeExp = parseNode("-1e300");
        EXPECT(negHugeExp.TryAsInt64(i64, &err) == IntReadStatus::RangeError);
        EXPECT(negHugeExp.TryAsUInt64(u64, &err) == IntReadStatus::RangeError);

        Node infOut;
        EXPECT(!Parse("1e400", infOut, &err));
    }

    // Object field-level locatable error reporting (Missing / TypeError / RangeError / PrecisionError)
    {
        const Node obj = parseNode(
            "{\"badType\":\"123\",\"badFrac\":1.5,\"badTiny1\":1.0000000000000001,"
            "\"badTinyMax\":2147483647.00000001,\"badExp\":1e100,\"negOne\":-1,"
            "\"overI32\":2147483648,\"badRange\":4294967296,\"okField\":42,\"okDot0\":1.0,\"okExp\":1e2}");
        int32_t i32 = 0;
        uint32_t u32 = 0;
        int64_t i64 = 0;
        std::string err;

        EXPECT(obj.TryGetUInt32("okField", u32, &err) == IntReadStatus::Ok && u32 == 42u);
        EXPECT(obj.TryGetInt("okField", i32, &err) == IntReadStatus::Ok && i32 == 42);
        EXPECT(obj.TryGetUInt("okField", u32, &err) == IntReadStatus::Ok && u32 == 42u);
        EXPECT(obj.TryGetInt("okDot0", i32, &err) == IntReadStatus::Ok && i32 == 1);
        EXPECT(obj.TryGetUInt("okExp", u32, &err) == IntReadStatus::Ok && u32 == 100u);

        EXPECT(obj.TryGetUInt32("missingField", u32, &err) == IntReadStatus::Missing);
        EXPECT(err.find("missingField") != std::string::npos);

        EXPECT(obj.TryGetInt64("badType", i64, &err) == IntReadStatus::TypeError);
        EXPECT(err.find("badType") != std::string::npos && err.find("string") != std::string::npos);

        EXPECT(obj.TryGetInt64("badFrac", i64, &err) == IntReadStatus::PrecisionError);
        EXPECT(err.find("badFrac") != std::string::npos);

        EXPECT(obj.TryGetInt("badTiny1", i32, &err) == IntReadStatus::PrecisionError);
        EXPECT(err.find("badTiny1") != std::string::npos);
        EXPECT(obj.TryGetUInt("badTiny1", u32, &err) == IntReadStatus::PrecisionError);
        EXPECT(err.find("badTiny1") != std::string::npos);

        EXPECT(obj.TryGetInt("badTinyMax", i32, &err) == IntReadStatus::PrecisionError);
        EXPECT(err.find("badTinyMax") != std::string::npos);
        EXPECT(obj.TryGetUInt("badTinyMax", u32, &err) == IntReadStatus::PrecisionError);
        EXPECT(err.find("badTinyMax") != std::string::npos);

        EXPECT(obj.TryGetInt("badExp", i32, &err) == IntReadStatus::RangeError);
        EXPECT(err.find("badExp") != std::string::npos);
        EXPECT(obj.TryGetUInt("negOne", u32, &err) == IntReadStatus::RangeError);
        EXPECT(err.find("negOne") != std::string::npos);
        EXPECT(obj.TryGetInt("overI32", i32, &err) == IntReadStatus::RangeError);
        EXPECT(err.find("overI32") != std::string::npos);
        EXPECT(obj.TryGetUInt("overI32", u32, &err) == IntReadStatus::Ok && u32 == 2147483648u);

        EXPECT(obj.TryGetUInt32("badRange", u32, &err) == IntReadStatus::RangeError);
        EXPECT(err.find("badRange") != std::string::npos);
    }
    std::printf("[INFO] R08 strict int32/uint32/int64/uint64 bounds & precision checks verified.\n");
}

void TestNativeCodeScanner()
{
    std::vector<uint8_t> img(0x4000, 0xCC);
    const uint32_t textRva = 0x1000;
    const uint32_t textSize = 0x1000;
    // Place `e8 <rel32 to 0x1200>` at 0x1100 and `48 8d 05 <rel32 to 0x3000>` at 0x1110.
    img[0x1100] = 0xE8;
    WriteRel32(img, 0x1100, 1, 5, 0x1200);
    WriteBytes(img, 0x1110, {0x48, 0x8D, 0x05, 0, 0, 0, 0});
    WriteRel32(img, 0x1110, 3, 7, 0x3000);

    const NativeCode::FunctionRange funcs[] = {
        {0x1100, 0x1150, 0},
        {0x1200, 0x1280, 0}
    };
    const NativeCode::Code code(img.data(), static_cast<uint32_t>(img.size()), textRva, textSize, funcs, 2);

    EXPECT(code.Match(0x1100, "E8 ?? ?? ?? ??"));
    EXPECT(code.Match(0x1110, "48 8d 05 ?? ?? ?? ??"));
    EXPECT(!code.Match(0x0F00, "E8 ?? ?? ?? ??"));
    EXPECT(code.Call(0x1100) == 0x1200u);
    EXPECT(code.Relative(0x1110, 3, 7) == 0x3000u);
    EXPECT(code.Containing(0x1110).begin == 0x1100u);
    EXPECT(code.Containing(0x1190).begin == 0u);
    const auto hits = code.Find("48 8D 05 ?? ?? ?? ??");
    EXPECT(hits.size() == 1 && hits[0] == 0x1110u);
}

void TestSyntheticDialogNavigationLocatorPositive()
{
    // Build a minimal synthetic PE image layout exercising LocateDialogNavigation end-to-end
    // and validating all 5 emitted CustomAdjJson keys + JSON roundtrip.
    std::vector<uint8_t> img(0x8000, 0x90);
    const uint32_t textRva = 0x1000;
    const uint32_t textSize = 0x3000;

    // Function layout in .text
    const uint32_t fnToolGuard   = 0x1100;
    const uint32_t fnToolCleanup = 0x1300;
    const uint32_t fnGetTools    = 0x1500;
    const uint32_t fnBeginCanvas = 0x1700;
    const uint32_t fnEndCanvas   = 0x1900;
    const uint32_t fnModalGuard  = 0x1B00;
    const uint32_t fnEndModal    = 0x1D00;
    const uint32_t fnCaller      = 0x1F00;
    const uint32_t fnSizedDel    = 0x2100;

    // Data / RTTI addresses in .rdata (0x5000+)
    const uint32_t toolVtableRva  = 0x5100;
    const uint32_t modalVtableRva = 0x5200;
    const uint32_t rttiDerivedRva = 0x5300;
    const uint32_t rttiBaseRva    = 0x5400;

    const char* sDerived = ".?AVPWToolManager@Planeswalker@@";
    const char* sBase    = ".?AVPWToolManagerBase@Planeswalker@@";
    std::memcpy(img.data() + rttiDerivedRva + 16, sDerived, std::strlen(sDerived) + 1);
    std::memcpy(img.data() + rttiBaseRva + 16, sBase, std::strlen(sBase) + 1);

    // 1. toolGuard: vtable init + getBefore + enter
    WriteBytes(img, fnToolGuard + 0x10, {
        0x41, 0x8B, 0xE8, 0x4C, 0x8B, 0xF2, 0x48, 0x8B, 0xD9,
        0x48, 0x8D, 0x05, 0, 0, 0, 0,
        0x48, 0x89, 0x01, 0x33, 0xC0,
        0x48, 0x89, 0x41, 0x08, 0x48, 0x89, 0x41, 0x10,
        0x48, 0x89, 0x41, 0x20, 0x48, 0x89, 0x41, 0x28, 0x89, 0x41, 0x18
    });
    WriteRel32(img, fnToolGuard + 0x10 + 9, 3, 7, toolVtableRva);

    WriteBytes(img, fnToolGuard + 0x50, {
        0x48, 0x8D, 0x4C, 0x24, 0x30,
        0xE8, 0, 0, 0, 0,
        0x90, 0x48, 0x8B, 0x4C, 0x24, 0x30, 0x48, 0x85, 0xC9, 0x74, 0x08, 0x83, 0xFD, 0x01, 0x74
    });
    WriteRel32(img, fnToolGuard + 0x50 + 5, 1, 5, fnGetTools);

    WriteBytes(img, fnToolGuard + 0x90, {
        0xBA, 0x01, 0x00, 0x00, 0x00,
        0xE8, 0, 0, 0, 0,
        0xC7, 0x43, 0x18, 0x02, 0x00, 0x00, 0x00
    });
    WriteRel32(img, fnToolGuard + 0x90 + 5, 1, 5, fnBeginCanvas);

    // 2. toolCleanup: vtable store + getAfter + leave
    WriteBytes(img, fnToolCleanup + 0x10, {
        0x48, 0x8B, 0xF1,
        0x48, 0x8D, 0x05, 0, 0, 0, 0,
        0x48, 0x89, 0x01, 0x48, 0x8B, 0x41, 0x08,
        0x48, 0x89, 0x44, 0x24, 0x30, 0x48, 0x8B, 0x49, 0x10, 0x48, 0x89, 0x4C, 0x24, 0x38
    });
    WriteRel32(img, fnToolCleanup + 0x10 + 3, 3, 7, toolVtableRva);

    WriteBytes(img, fnToolCleanup + 0x50, {
        0x48, 0x8D, 0x4C, 0x24, 0x20,
        0xE8, 0, 0, 0, 0,
        0x48, 0x8B, 0x4C, 0x24, 0x20, 0x48, 0x85, 0xC9, 0x74
    });
    WriteRel32(img, fnToolCleanup + 0x50 + 5, 1, 5, fnGetTools);

    WriteBytes(img, fnToolCleanup + 0x80, {
        0x48, 0x8D, 0x54, 0x24, 0x40,
        0xE8, 0, 0, 0, 0,
        0x48, 0x8B, 0x5C, 0x24, 0x28
    });
    WriteRel32(img, fnToolCleanup + 0x80 + 5, 1, 5, fnEndCanvas);

    // 3. getTools RTTI dynamic_cast sequence
    WriteBytes(img, fnGetTools + 0x10, {
        0x4C, 0x8D, 0x0D, 0, 0, 0, 0,
        0x4C, 0x8D, 0x05, 0, 0, 0, 0,
        0x33, 0xD2, 0x48, 0x8B, 0x0B, 0xE8
    });
    WriteRel32(img, fnGetTools + 0x10, 3, 7, rttiDerivedRva);
    WriteRel32(img, fnGetTools + 0x10 + 7, 3, 7, rttiBaseRva);

    // 4. beginCanvas ABI prologue
    WriteBytes(img, fnBeginCanvas, {
        0x48, 0x89, 0x5C, 0x24, 0x10, 0x57, 0x48, 0x83, 0xEC, 0x60, 0x8B, 0xFA, 0x48, 0x8B, 0xD9,
        0x48, 0x8D, 0x54, 0x24, 0x50, 0x48, 0x8B, 0x49, 0x40,
        0xE8, 0, 0, 0, 0,
        0x90, 0x0F, 0x57, 0xC0, 0xF3, 0x0F, 0x7F, 0x44, 0x24, 0x30
    });

    // 5. endCanvas ABI prologue (legacyCleanup variant) + shared ref decrement
    WriteBytes(img, fnEndCanvas, {
        0x48, 0x89, 0x5C, 0x24, 0x18, 0x48, 0x89, 0x54, 0x24, 0x10, 0x56, 0x57, 0x41, 0x56,
        0x48, 0x81, 0xEC, 0x90, 0x00, 0x00, 0x00,
        0x4C, 0x8B, 0xF2, 0x48, 0x8B, 0xD9, 0x33, 0xF6, 0x8D, 0x7E, 0xFF,
        0x39, 0xB1, 0xA0, 0x00, 0x00, 0x00,
        0x74, 0x10, 0x48, 0x8B, 0x0A, 0x48, 0x85, 0xC9, 0x74, 0x08, 0xE8
    });
    WriteBytes(img, fnEndCanvas + 0x60, {
        0x49, 0x8B, 0x5E, 0x08, 0x48, 0x85, 0xDB, 0x74, 0x08, 0x8B, 0xC7, 0xF0, 0x0F, 0xC1, 0x43, 0x08
    });

    // 6. modalGuard & endModal & sizedDelete & caller
    WriteBytes(img, fnModalGuard + 0x10, {
        0x41, 0x8B, 0xF8, 0x44, 0x8B, 0xFA, 0x48, 0x8B, 0xF1, 0x48, 0x89, 0x4D, 0x87,
        0x48, 0x8D, 0x05, 0, 0, 0, 0,
        0x48, 0x89, 0x01, 0x48, 0x8D, 0x59, 0x08
    });
    WriteRel32(img, fnModalGuard + 0x10 + 13, 3, 7, modalVtableRva);

    WriteBytes(img, fnEndModal + 0x10, {
        0x48, 0x8B, 0xD9,
        0x48, 0x8D, 0x05, 0, 0, 0, 0,
        0x48, 0x89, 0x01,
        0xE8, 0, 0, 0, 0,
        0x90, 0xEB, 0x05
    });
    WriteRel32(img, fnEndModal + 0x10 + 3, 3, 7, modalVtableRva);

    WriteBytes(img, fnSizedDel + 0x10, {
        0xE8, 0, 0, 0, 0,
        0xF6, 0xC3, 0x01, 0x74, 0x08, 0xBA, 0x60, 0x00, 0x00, 0x00, 0x48, 0x8B, 0xCF
    });
    WriteRel32(img, fnSizedDel + 0x10, 1, 5, fnEndModal);

    WriteBytes(img, fnCaller + 0x10, {
        0x33, 0xD2, 0x44, 0x8D, 0x42, 0x04, 0x48, 0x8D, 0x8D, 0x10, 0x00, 0x00, 0x00,
        0xE8, 0, 0, 0, 0,
        0x90, 0x0F, 0x28, 0x44, 0x24, 0x40
    });
    WriteRel32(img, fnCaller + 0x10 + 13, 1, 5, fnModalGuard);
    WriteBytes(img, fnCaller + 0x30, {
        0x41, 0xB8, 0x01, 0x00, 0x00, 0x00, 0x48, 0x8D, 0x55, 0x20, 0x48, 0x8D, 0x4D, 0x30,
        0xE8, 0, 0, 0, 0,
        0x90
    });
    WriteRel32(img, fnCaller + 0x30 + 14, 1, 5, fnToolGuard);

    // Unwind table (.pdata) at 0x6000
    const uint32_t unwindRva = 0x6000;
    const NativeCode::FunctionRange funcs[] = {
        {fnToolGuard,   fnToolGuard + 0x100,   0},
        {fnToolCleanup, fnToolCleanup + 0x100, 0},
        {fnGetTools,    fnGetTools + 0x100,    0},
        {fnBeginCanvas, fnBeginCanvas + 0x100, 0},
        {fnEndCanvas,   fnEndCanvas + 0x100,   0},
        {fnModalGuard,  fnModalGuard + 0x100,  0},
        {fnEndModal,    fnEndModal + 0x100,    0},
        {fnCaller,      fnCaller + 0x100,      0},
        {fnSizedDel,    fnSizedDel + 0x100,    0},
    };
    const uint32_t unwindSize = static_cast<uint32_t>(sizeof(funcs));
    std::memcpy(img.data() + unwindRva, funcs, unwindSize);

    CustomAdjJson::Node entries = CustomAdjJson::Node::MakeObject();
    std::ostringstream log;
    const bool ok = CustomAdjustmentLayer::LocateDialogNavigation(
        img.data(), static_cast<uint32_t>(img.size()),
        textRva, textSize, unwindRva, unwindSize, entries, log);
    EXPECT(ok);
    EXPECT(entries.GetUInt("CustomAdjustment_DialogGetToolManager") == fnGetTools);
    EXPECT(entries.GetUInt("CustomAdjustment_DialogBeginCanvas") == fnBeginCanvas);
    EXPECT(entries.GetUInt("CustomAdjustment_DialogEndCanvas") == fnEndCanvas);
    EXPECT(entries.GetUInt("CustomAdjustment_DialogBeginModal") == fnModalGuard);
    EXPECT(entries.GetUInt("CustomAdjustment_DialogEndModal") == fnEndModal);

    // JSON serialization roundtrip equivalence check
    const std::string json = CustomAdjJson::Serialize(entries, true);
    CustomAdjJson::Node reparsed;
    std::string err;
    EXPECT(CustomAdjJson::Parse(json, reparsed, &err));
    EXPECT(err.empty());
    EXPECT(reparsed == entries);
}

void TestLocatorErrorGuards()
{
    CustomAdjJson::Node entries = CustomAdjJson::Node::MakeObject();
    std::ostringstream log;

    EXPECT(!CustomAdjustmentLayer::Locate(nullptr, 0, 0, 0, 0, 0, entries, log));
    EXPECT(!CustomAdjustmentLayer::LocateDialogNavigation(nullptr, 0, 0, 0, 0, 0, entries, log));
    EXPECT(!CustomAdjustmentLayer::LocateNativeMenu(nullptr, 0, 0, 0, 0, 0, entries, log));
    EXPECT(!CustomAdjustmentLayer::LocateCommandCatalog(nullptr, 0, 0, 0, 0, 0, entries, log));
    EXPECT(!CustomAdjustmentLayer::LocateCommandBindings(nullptr, 0, 0, 0, 0, 0, entries, log));

    std::vector<uint8_t> dummy(4096, 0x90);
    EXPECT(!CustomAdjustmentLayer::Locate(dummy.data(), static_cast<uint32_t>(dummy.size()),
        0x100, 0x800, 0x900, 7, entries, log));
    EXPECT(!CustomAdjustmentLayer::Locate(dummy.data(), static_cast<uint32_t>(dummy.size()),
        0x100, 0x800, 0x900, 24, entries, log));
    EXPECT(entries.Empty());
}
} // namespace

int main(int argc, char** argv)
{
    for (int i = 1; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--negative-control") == 0)
        {
            EXPECT(1 == 2); // Intentional failure to prove assertions are live
            std::printf("[NEGATIVE-CONTROL] executed=%d failures=%d\n", gChecksExecuted, gFailures);
            return gFailures > 0 ? 1 : 0;
        }
    }

    TestJsonRoundtripAndTypes();
    TestJsonMalformedTolerance();
    TestJsonLocaleIndependence();
    TestJsonSurrogatesAndUtf8Validation();
    TestJsonStrictIntegerBounds();
    TestNativeCodeScanner();
    TestSyntheticDialogNavigationLocatorPositive();
    TestLocatorErrorGuards();

    if (gFailures == 0)
    {
        std::printf("[PASS] custom_adj_locator_tests: %d checks passed (0 JsonCpp deps).\n", gChecksExecuted);
        return 0;
    }
    std::printf("[FAIL] custom_adj_locator_tests: %d failure(s) out of %d checks.\n", gFailures, gChecksExecuted);
    return 1;
}
