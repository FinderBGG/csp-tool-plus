#include "../CustomAdjJson.h"
#include "../CustomAdjustmentLayer.h"
#include "../NativeCode.h"

#include <Windows.h>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace
{
int gFailures = 0;

void Check(bool cond, const char* expr, int line)
{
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

int main()
{
    TestJsonRoundtripAndTypes();
    TestJsonMalformedTolerance();
    TestNativeCodeScanner();
    TestSyntheticDialogNavigationLocatorPositive();
    TestLocatorErrorGuards();

    if (gFailures == 0)
    {
        std::printf("[PASS] custom_adj_locator_tests: all checks passed (0 JsonCpp deps).\n");
        return 0;
    }
    std::printf("[FAIL] custom_adj_locator_tests: %d failure(s).\n", gFailures);
    return 1;
}
