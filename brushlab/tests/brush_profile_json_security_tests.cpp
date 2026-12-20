// Round-2 Security & Edge-Case Regression Suite for Channel A (X01, X02, S02).
// Compiled with /UNDEBUG (standard assert() guaranteed active).
// Covers:
//   - X01: Locale-independent JSON number parsing across C / de-DE / zh-CN
//          (BrushHostProfileV2.cpp + ChannelAProfileRuntime.h JsonMini::Parser)
//   - X02: Strict UTF-16 surrogate & raw RFC 3629 UTF-8 validation
//          (lone low \uDC00, lone high \uD800, reversed \uDC00\uD800, valid 4-byte pairs,
//           overlong / raw surrogate / out-of-range / truncated UTF-8)
//   - S02: Unified Profile source, trustState, purpose, codeHashState, allowedModuleScopeMask,
//          index.json digest/size/revision verification, production AppData & auto_*.json blocking,
//          explicit dev-override env/sentinel handling, and shared HostProfileV2View scope gating.

#ifdef NDEBUG
#error "X01/X02/S02 security test suite must never be compiled with NDEBUG (B07 rule)"
#endif

#include "BrushHostProfileV2.h"
#include "SemanticAutoResolver.h"
#include "ChannelAProfileRuntime.h"

#include <cassert>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

int gChecks = 0;

void Expect(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] %s\n", msg);
        assert(cond);
    }
    ++gChecks;
}

bool Near(double a, double b, double eps = 1e-12) noexcept {
    return std::fabs(a - b) <= eps;
}

void WriteFileBytes(const std::wstring& path, const std::string& data) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    assert(f != INVALID_HANDLE_VALUE);
    DWORD wr = 0;
    if (!data.empty()) {
        assert(WriteFile(f, data.data(), static_cast<DWORD>(data.size()), &wr, nullptr) != 0);
        assert(wr == data.size());
    }
    CloseHandle(f);
}

void CreateDirRecursive(const std::wstring& dir) {
    size_t pos = 0;
    while ((pos = dir.find_first_of(L"\\/", pos + 1)) != std::wstring::npos) {
        std::wstring sub = dir.substr(0, pos);
        if (sub.size() >= 2 && sub.back() != L':') {
            CreateDirectoryW(sub.c_str(), nullptr);
        }
    }
    CreateDirectoryW(dir.c_str(), nullptr);
}

// Builds a minimal syntactically valid BrushLab HostProfileV2 JSON with all required RVAs,
// constants, and 1 valid guard so ParseBrushLabJson succeeds deterministically in offline tests.
std::string MakeSyntheticProfileJson(
    const std::string& hostSha,
    uint32_t revision,
    bool forceOverride = false,
    const std::string& codeSectionHash = "") {
    const auto base = BrushLabProfileV2::MakeBuiltin515Profile();
    std::ostringstream oss;
    oss << "{\n"
        << "  \"schemaVersion\": 2,\n"
        << "  \"profileRevision\": " << revision << ",\n"
        << "  \"minPluginAbi\": 2,\n"
        << "  \"maxPluginAbi\": 2,\n"
        << "  \"forceOverride\": " << (forceOverride ? "true" : "false") << ",\n"
        << "  \"host\": {\n"
        << "    \"sha256\": \"" << hostSha << "\",\n"
        << "    \"family\": \"csp_ex\",\n"
        << "    \"version\": \"5.2.1.0\",\n"
        << "    \"displayName\": \"Synthetic Test Host\",\n"
        << "    \"isPacked\": false";
    if (!codeSectionHash.empty()) {
        oss << ",\n    \"codeSectionHash\": \"" << codeSectionHash << "\"";
    }
    oss << "\n  },\n"
        << "  \"modules\": {\n"
        << "    \"channelA.brushLab\": {\n"
        << "      \"verified\": true,\n"
        << "      \"rvas\": {\n";
    bool first = true;
    for (const auto& kv : base.allRvas) {
        if (!first) oss << ",\n";
        first = false;
        oss << "        \"" << kv.first << "\": " << kv.second;
    }
    oss << ",\n        \"Paint.InvalidateCallers\": ["
        << base.paint.InvalidateCallers[0] << ", " << base.paint.InvalidateCallers[1] << "],\n"
        << "        \"Queue.EnqueueReturns\": [";
    for (size_t i = 0; i < base.queue.EnqueueReturns.size(); ++i) {
        if (i) oss << ", ";
        oss << base.queue.EnqueueReturns[i];
    }
    oss << "]\n      },\n"
        << "      \"constants\": {\n"
        << "        \"imageSize\": " << base.imageSize << ",\n"
        << "        \"timeDateStamp\": " << base.timeDateStamp << ",\n"
        << "        \"textBegin\": " << base.textBegin << ",\n"
        << "        \"textEnd\": " << base.textEnd << ",\n"
        << "        \"textVirtualEnd\": " << base.textVirtualEnd << ",\n"
        << "        \"rdataBegin\": " << base.rdataBegin << ",\n"
        << "        \"rdataEnd\": " << base.rdataEnd << "\n"
        << "      },\n"
        << "      \"guards\": [\n"
        << "        {\"rva\": 4096, \"kind\": \"prologue\", \"symbol\": \"Test.Guard\", \"pattern\": \"48 89 5c 24 08\"}\n"
        << "      ]\n"
        << "    }\n"
        << "  }\n"
        << "}\n";
    return oss.str();
}

std::string MakeIndexJson(
    const std::string& hostSha,
    const std::string& fileName,
    uint64_t fileSize,
    const std::string& fileSha256,
    uint32_t revision,
    uint32_t minAbi = 2,
    uint32_t maxAbi = 2) {
    std::ostringstream oss;
    oss << "{\n"
        << "  \"schemaVersion\": 2,\n"
        << "  \"pluginAbiVersion\": 2,\n"
        << "  \"profileCount\": 1,\n"
        << "  \"profiles\": [\n"
        << "    {\n"
        << "      \"sha256\": \"" << hostSha << "\",\n"
        << "      \"file\": \"" << fileName << "\",\n"
        << "      \"fileSize\": " << fileSize << ",\n"
        << "      \"fileSha256\": \"" << fileSha256 << "\",\n"
        << "      \"profileRevision\": " << revision << ",\n"
        << "      \"minPluginAbi\": " << minAbi << ",\n"
        << "      \"maxPluginAbi\": " << maxAbi << "\n"
        << "    }\n"
        << "  ]\n"
        << "}\n";
    return oss.str();
}

void RunX01LocaleTests() {
    struct LocaleCase {
        const char* label;
        const char* candidates[3];
    };
    const LocaleCase locales[] = {
        {"C", {"C", nullptr, nullptr}},
        {"de-DE", {"de-DE", "de_DE", "German_Germany.1252"}},
        {"zh-CN", {"zh-CN", "zh_CN", "Chinese_China.936"}},
    };

    for (const auto& lc : locales) {
        const char* applied = nullptr;
        for (const char* cand : lc.candidates) {
            if (!cand) continue;
            applied = std::setlocale(LC_ALL, cand);
            if (applied) break;
        }
        // Require de-DE (comma decimal separator) to actually activate on this Windows host!
        Expect(applied != nullptr, "setlocale activated test locale");
        if (std::strcmp(lc.label, "de-DE") == 0) {
            const lconv* conv = std::localeconv();
            Expect(conv && conv->decimal_point && conv->decimal_point[0] == ',',
                   "de-DE LC_NUMERIC decimal_point is comma");
        }

        // 1. Valid floating-point numbers (BrushLab + ChannelAClean JsonMini)
        struct FloatCase { const char* json; double expected; };
        const FloatCase floats[] = {
            {"1.5", 1.5},
            {"-0.0", 0.0},
            {"3.14159265", 3.14159265},
            {"0.000125", 0.000125},
            {"-123.456", -123.456},
            {"1.5e-2", 0.015},
            {"1E+10", 1e10},
            {"-2.5e-4", -0.00025},
            {"0e0", 0.0},
        };
        for (const auto& fc : floats) {
            BrushLabProfileV2::JsonParsedNumber num{};
            Expect(BrushLabProfileV2::ParseJsonNumberStrict(fc.json, std::strlen(fc.json), num) &&
                   num.kind == BrushLabProfileV2::JsonParsedNumber::Kind::Double &&
                   Near(num.d, fc.expected),
                   "BrushLab X01 float parsed identically across locales");

            ChannelAClean::JsonMini::Value mv{};
            ChannelAClean::JsonMini::Parser mp(fc.json, std::strlen(fc.json));
            Expect(mp.Parse(mv) && mv.kind == ChannelAClean::JsonMini::Value::Kind::Double &&
                   Near(mv.d, fc.expected),
                   "ChannelAClean JsonMini X01 float parsed identically across locales");
        }

        // 2. Valid integers
        {
            BrushLabProfileV2::JsonParsedNumber n0{}, nNeg{}, nMaxU64{}, nMinI64{};
            Expect(BrushLabProfileV2::ParseJsonNumberStrict("0", 1, n0) &&
                   n0.kind == BrushLabProfileV2::JsonParsedNumber::Kind::UInt && n0.u == 0u,
                   "X01 integer 0");
            Expect(BrushLabProfileV2::ParseJsonNumberStrict("-42", 3, nNeg) &&
                   nNeg.kind == BrushLabProfileV2::JsonParsedNumber::Kind::Int && nNeg.i == -42,
                   "X01 negative integer -42");
            const char* u64s = "18446744073709551615";
            Expect(BrushLabProfileV2::ParseJsonNumberStrict(u64s, std::strlen(u64s), nMaxU64) &&
                   nMaxU64.kind == BrushLabProfileV2::JsonParsedNumber::Kind::UInt &&
                   nMaxU64.u == 18446744073709551615ull,
                   "X01 UINT64_MAX");
            const char* i64s = "-9223372036854775808";
            Expect(BrushLabProfileV2::ParseJsonNumberStrict(i64s, std::strlen(i64s), nMinI64) &&
                   nMinI64.kind == BrushLabProfileV2::JsonParsedNumber::Kind::Int &&
                   nMinI64.i == (-9223372036854775807ll - 1ll),
                   "X01 INT64_MIN");
        }

        // 3. Full JSON object with floats under active locale
        {
            const char* obj = "{\"schemaVersion\":2,\"scale\":1.5,\"ratio\":-0.25,\"sci\":1.5e-2}";
            Expect(BrushLabProfileV2::ParseJsonStrictForTests(obj, std::strlen(obj)),
                   "X01 JSON object with floats parses under active locale");
            ChannelAClean::JsonMini::Value mv{};
            ChannelAClean::JsonMini::Parser mp(obj, std::strlen(obj));
            Expect(mp.Parse(mv), "ChannelAClean JsonMini object with floats parses under active locale");
        }

        // 4. Invalid numbers MUST be rejected under EVERY locale (especially comma-decimal "1,5" in de-DE!)
        const char* badNums[] = {
            "1,5", "01", "-01", ".5", "1.", "1e", "1e+", "1e400", "+1", "NaN", "Infinity",
        };
        for (const char* bn : badNums) {
            BrushLabProfileV2::JsonParsedNumber num{};
            Expect(!BrushLabProfileV2::ParseJsonNumberStrict(bn, std::strlen(bn), num),
                   "BrushLab X01 rejects invalid/comma/overflow number");
            ChannelAClean::JsonMini::Value mv{};
            ChannelAClean::JsonMini::Parser mp(bn, std::strlen(bn));
            Expect(!mp.Parse(mv), "ChannelAClean JsonMini X01 rejects invalid/comma/overflow number");
        }
    }

    std::setlocale(LC_ALL, "C");
}

void RunX02SurrogateAndUtf8Tests() {
    auto checkRejectBoth = [](const std::string& jsonStr, const char* label) {
        std::string out;
        Expect(!BrushLabProfileV2::ParseJsonStringStrict(jsonStr.data(), jsonStr.size(), out), label);
        ChannelAClean::JsonMini::Value mv{};
        ChannelAClean::JsonMini::Parser mp(jsonStr.data(), jsonStr.size());
        Expect(!mp.Parse(mv), label);
    };

    auto checkAcceptBoth = [](const std::string& jsonStr, const std::string& expectedBytes, const char* label) {
        std::string out;
        Expect(BrushLabProfileV2::ParseJsonStringStrict(jsonStr.data(), jsonStr.size(), out) &&
               out == expectedBytes, label);
        ChannelAClean::JsonMini::Value mv{};
        ChannelAClean::JsonMini::Parser mp(jsonStr.data(), jsonStr.size());
        Expect(mp.Parse(mv) && mv.kind == ChannelAClean::JsonMini::Value::Kind::String &&
               mv.s == expectedBytes, label);
    };

    // 1. Lone low surrogates (exact X02 repro + boundaries)
    checkRejectBoth("\"\\uDC00\"", "X02 reject lone low surrogate \\uDC00");
    checkRejectBoth("\"\\uDFFF\"", "X02 reject lone low surrogate \\uDFFF");
    checkRejectBoth("\"abc\\uDC00xyz\"", "X02 reject embedded lone low surrogate");

    // 2. Lone high surrogates & malformed pairs
    checkRejectBoth("\"\\uD800\"", "X02 reject lone high surrogate \\uD800");
    checkRejectBoth("\"\\uDBFF\"", "X02 reject lone high surrogate \\uDBFF");
    checkRejectBoth("\"\\uD83Dabc\"", "X02 reject high surrogate followed by ASCII");
    checkRejectBoth("\"\\uD83D\\u0041\"", "X02 reject high surrogate followed by BMP");
    checkRejectBoth("\"\\uD83D\\uD83D\"", "X02 reject double high surrogate");
    checkRejectBoth("\"\\uDC00\\uD800\"", "X02 reject reversed surrogate pair \\uDC00\\uD800");
    checkRejectBoth("\"\\uDE00\\uD83D\"", "X02 reject reversed emoji surrogate pair");
    checkRejectBoth("\"\\uD83\"", "X02 reject truncated \\u escape");
    checkRejectBoth("\"\\uD83D\\uDE0\"", "X02 reject truncated low surrogate escape");

    // 3. Valid surrogate pairs -> exact 4-byte UTF-8
    checkAcceptBoth("\"\\uD83D\\uDE00\"", std::string("\xF0\x9F\x98\x80", 4),
                    "X02 valid emoji pair \\uD83D\\uDE00 -> 4B UTF-8");
    checkAcceptBoth("\"\\uD800\\uDC00\"", std::string("\xF0\x90\x80\x80", 4),
                    "X02 valid min supplementary pair \\uD800\\uDC00 -> 4B UTF-8");
    checkAcceptBoth("\"\\uDBFF\\uDFFF\"", std::string("\xF4\x8F\xBF\xBF", 4),
                    "X02 valid max supplementary pair \\uDBFF\\uDFFF -> 4B UTF-8");

    // 4. Valid BMP boundary escapes (just outside surrogate range 0xD800..0xDFFF)
    checkAcceptBoth("\"\\uD7FF\"", std::string("\xED\x9F\xBF", 3), "X02 valid U+D7FF");
    checkAcceptBoth("\"\\uE000\"", std::string("\xEE\x80\x80", 3), "X02 valid U+E000");
    checkAcceptBoth("\"\\u4E2D\"", std::string("\xE4\xB8\xAD", 3), "X02 valid CJK U+4E2D");

    // 5. Raw UTF-8 validation (valid & invalid sequences)
    checkAcceptBoth(std::string("\"") + std::string("\xE4\xB8\xAD\xE6\x96\x87", 6) + "\"",
                    std::string("\xE4\xB8\xAD\xE6\x96\x87", 6), "X02 valid raw UTF-8 Chinese");
    checkAcceptBoth(std::string("\"") + std::string("\xF0\x9F\x98\x80", 4) + "\"",
                    std::string("\xF0\x9F\x98\x80", 4), "X02 valid raw 4-byte UTF-8 emoji");

    checkRejectBoth(std::string("\"") + std::string("\xC0\xAF", 2) + "\"", "X02 reject raw overlong 2B C0 AF");
    checkRejectBoth(std::string("\"") + std::string("\xE0\x80\xAF", 3) + "\"", "X02 reject raw overlong 3B E0 80 AF");
    checkRejectBoth(std::string("\"") + std::string("\xF0\x80\x80\xAF", 4) + "\"", "X02 reject raw overlong 4B F0 80 80 AF");
    checkRejectBoth(std::string("\"") + std::string("\xED\xA0\x80", 3) + "\"", "X02 reject raw UTF-8 surrogate U+D800");
    checkRejectBoth(std::string("\"") + std::string("\xED\xB0\x80", 3) + "\"", "X02 reject raw UTF-8 surrogate U+DC00");
    checkRejectBoth(std::string("\"") + std::string("\xF4\x90\x80\x80", 4) + "\"", "X02 reject raw UTF-8 > U+10FFFF");
    checkRejectBoth(std::string("\"") + std::string("\xE2\x82", 2) + "\"", "X02 reject truncated raw UTF-8 E2 82");
    checkRejectBoth(std::string("\"") + std::string("\x80", 1) + "\"", "X02 reject stray continuation byte 0x80");
    checkRejectBoth(std::string("\"") + std::string("\x01", 1) + "\"", "X02 reject unescaped control byte 0x01");
}

void RunS02ProfileTrustMatrixTests(const std::wstring& workDir) {
    const std::string hostSha = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    const std::string otherSha = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
    const std::string goodCodeHash = "1111111111111111111111111111111111111111111111111111111111111111";
    const std::string badCodeHash = "2222222222222222222222222222222222222222222222222222222222222222";

    const std::string validRev5 = MakeSyntheticProfileJson(hostSha, 5, false);
    const std::string validRev5WithCodeHash = MakeSyntheticProfileJson(hostSha, 5, false, goodCodeHash);
    const std::string appDataRev9Force = MakeSyntheticProfileJson(hostSha, 9, true);

    // ------------------------------------------------------------------
    // Part A: Shared HostProfileV2View Scope & Trust Gating Matrix
    // ------------------------------------------------------------------
    auto makeView = [&](CspProfileV2::ProfileSource src,
                        CspProfileV2::ProfileTrustState trust,
                        CspProfileV2::ProfilePurpose purpose,
                        CspProfileV2::ProfileCodeHashState codeHash,
                        uint32_t scopeMask,
                        const std::string* jsonPayload) {
        CspProfileV2::HostProfileV2View v{};
        v.structSize = sizeof(CspProfileV2::HostProfileV2View);
        v.abiVersion = CspProfileV2::kPluginAbiVersion;
        v.stageAReady = 1u;
        v.stageBReady = 1u;
        v.profileRevision = 5u;
        v.source = static_cast<uint32_t>(src);
        v.family = static_cast<uint32_t>(CspProfileV2::HostFamily::CspEx);
        v.hasProfile = 1u;
        v.exeSha256 = hostSha.c_str();
        v.rawJsonUtf8 = jsonPayload ? jsonPayload->c_str() : nullptr;
        v.rawJsonLength = jsonPayload ? static_cast<uint32_t>(jsonPayload->size()) : 0u;
        v.trustState = static_cast<uint32_t>(trust);
        v.purpose = static_cast<uint32_t>(purpose);
        v.codeHashState = static_cast<uint32_t>(codeHash);
        v.allowedModuleScopeMask = scopeMask;
        return v;
    };

    {
        // A1: Official VerifiedInstall with kProfileScopeAllOfficial -> ACCEPTED (codeHashState preserved as NotConfigured!)
        const auto v = makeView(CspProfileV2::ProfileSource::InstallJson,
                                CspProfileV2::ProfileTrustState::VerifiedInstall,
                                CspProfileV2::ProfilePurpose::ProductionOfficial,
                                CspProfileV2::ProfileCodeHashState::NotConfigured,
                                CspProfileV2::kProfileScopeAllOfficial, &validRev5);
        BrushLabProfileV2::BrushLabRuntimeProfile prof{};
        BrushLabProfileV2::ProfileResolutionDecision dec{};
        bool fatal = false;
        Expect(BrushLabProfileV2::EvaluateSharedViewCandidate(&v, hostSha, prof, dec, fatal),
               "S02 shared view VerifiedInstall+AllOfficial accepted");
        Expect(!fatal && dec.usable &&
               prof.trustState == CspProfileV2::ProfileTrustState::VerifiedInstall &&
               prof.purpose == CspProfileV2::ProfilePurpose::ProductionOfficial &&
               prof.codeHashState == CspProfileV2::ProfileCodeHashState::NotConfigured &&
               prof.codeHashState != CspProfileV2::ProfileCodeHashState::Verified,
               "S02 shared view preserves NotConfigured without faking Verified");
    }
    {
        // A2: ScanCacheT1Only (only kProfileScopeChannelBT1) -> REJECTED by BrushLab!
        const auto v = makeView(CspProfileV2::ProfileSource::ScanCache,
                                CspProfileV2::ProfileTrustState::ScanCacheT1Only,
                                CspProfileV2::ProfilePurpose::RuntimeScanT1Only,
                                CspProfileV2::ProfileCodeHashState::NotConfigured,
                                CspProfileV2::kProfileScopeChannelBT1, &validRev5);
        BrushLabProfileV2::BrushLabRuntimeProfile prof{};
        BrushLabProfileV2::ProfileResolutionDecision dec{};
        bool fatal = false;
        Expect(!BrushLabProfileV2::EvaluateSharedViewCandidate(&v, hostSha, prof, dec, fatal) && !fatal && !dec.usable,
               "S02 shared view ScanCacheT1Only rejected by BrushLab");
        Expect(dec.reason.find("shared_view_scope_denied") != std::string::npos,
               "S02 ScanCacheT1Only reports shared_view_scope_denied");
    }
    {
        // A3: Untrusted view -> REJECTED even if scope mask claims AllOfficial
        const auto v = makeView(CspProfileV2::ProfileSource::InstallJson,
                                CspProfileV2::ProfileTrustState::Untrusted,
                                CspProfileV2::ProfilePurpose::None,
                                CspProfileV2::ProfileCodeHashState::NotConfigured,
                                CspProfileV2::kProfileScopeAllOfficial, &validRev5);
        BrushLabProfileV2::BrushLabRuntimeProfile prof{};
        BrushLabProfileV2::ProfileResolutionDecision dec{};
        bool fatal = false;
        Expect(!BrushLabProfileV2::EvaluateSharedViewCandidate(&v, hostSha, prof, dec, fatal) && !dec.usable,
               "S02 shared view Untrusted rejected");
    }
    {
        // A4: Missing kProfileScopeBrushLab (only ChannelACore) -> REJECTED
        const auto v = makeView(CspProfileV2::ProfileSource::InstallJson,
                                CspProfileV2::ProfileTrustState::VerifiedInstall,
                                CspProfileV2::ProfilePurpose::ProductionOfficial,
                                CspProfileV2::ProfileCodeHashState::Verified,
                                CspProfileV2::kProfileScopeChannelACore, &validRev5);
        BrushLabProfileV2::BrushLabRuntimeProfile prof{};
        BrushLabProfileV2::ProfileResolutionDecision dec{};
        bool fatal = false;
        Expect(!BrushLabProfileV2::EvaluateSharedViewCandidate(&v, hostSha, prof, dec, fatal) && !dec.usable,
               "S02 shared view missing kProfileScopeBrushLab rejected");
    }
    {
        // A5: codeHashState == Mismatch or ReadFailed -> FATAL REJECTED (cannot be bypassed by fallback)
        for (auto badState : {CspProfileV2::ProfileCodeHashState::Mismatch, CspProfileV2::ProfileCodeHashState::ReadFailed}) {
            const auto v = makeView(CspProfileV2::ProfileSource::InstallJson,
                                    CspProfileV2::ProfileTrustState::VerifiedInstall,
                                    CspProfileV2::ProfilePurpose::ProductionOfficial,
                                    badState,
                                    CspProfileV2::kProfileScopeAllOfficial, &validRev5);
            BrushLabProfileV2::BrushLabRuntimeProfile prof{};
            BrushLabProfileV2::ProfileResolutionDecision dec{};
            bool fatal = false;
            Expect(!BrushLabProfileV2::EvaluateSharedViewCandidate(&v, hostSha, prof, dec, fatal) &&
                   fatal && !dec.usable && dec.status == CspProfileV2::ModuleStatus::GuardMismatch,
                   "S02 shared view codeHash Mismatch/ReadFailed fails closed fatally");
        }
    }
    {
        // A6: Builtin 5.1.5 shared view with null rawJsonUtf8 -> ACCEPTED as CompiledBuiltin
        const std::string sha515 = BrushHostProfile::HostSha256;
        auto v = makeView(CspProfileV2::ProfileSource::Builtin,
                          CspProfileV2::ProfileTrustState::CompiledBuiltin,
                          CspProfileV2::ProfilePurpose::ProductionOfficial,
                          CspProfileV2::ProfileCodeHashState::NotConfigured,
                          CspProfileV2::kProfileScopeAllOfficial, nullptr);
        v.exeSha256 = sha515.c_str();
        BrushLabProfileV2::BrushLabRuntimeProfile prof{};
        BrushLabProfileV2::ProfileResolutionDecision dec{};
        bool fatal = false;
        Expect(BrushLabProfileV2::EvaluateSharedViewCandidate(&v, sha515, prof, dec, fatal) &&
               dec.usable && prof.trustState == CspProfileV2::ProfileTrustState::CompiledBuiltin,
               "S02 shared view Builtin 5.1.5 accepted");
    }

    // ------------------------------------------------------------------
    // Part B: Standalone Disk Matrix (Production vs Dev Override & Index/Hash)
    // ------------------------------------------------------------------
    const std::wstring wHostSha(hostSha.begin(), hostSha.end());
    auto okCodeHashFn = [&](std::string& out) -> bool { out = goodCodeHash; return true; };
    auto mismatchCodeHashFn = [&](std::string& out) -> bool { out = badCodeHash; return true; };
    auto failCodeHashFn = [&](std::string&) -> bool { return false; };

    // M1: Normal index-verified install profile in production -> ACCEPTED
    {
        const std::wstring caseDir = workDir + L"\\m1_normal";
        const std::wstring instDir = caseDir + L"\\install\\profiles";
        const std::wstring appDir = caseDir + L"\\appdata";
        CreateDirRecursive(instDir);
        CreateDirRecursive(appDir + L"\\profiles");

        const std::wstring profFile = instDir + L"\\" + wHostSha + L".json";
        WriteFileBytes(profFile, validRev5);
        std::string fileSha;
        Expect(BrushLabProfileV2::ComputeFileSha256Hex(profFile.c_str(), fileSha), "M1 sha256 computed");
        WriteFileBytes(instDir + L"\\index.json",
                       MakeIndexJson(hostSha, hostSha + ".json", validRev5.size(), fileSha, 5));

        BrushLabProfileV2::BrushLabRuntimeProfile prof{};
        BrushLabProfileV2::ProfileResolutionDecision dec{};
        Expect(BrushLabProfileV2::ResolveStandaloneProfile(
                   instDir, appDir, hostSha, false, okCodeHashFn, prof, dec),
               "S02 M1 verified install accepted in production");
        Expect(dec.usable &&
               dec.source == CspProfileV2::ProfileSource::InstallJson &&
               dec.trustState == CspProfileV2::ProfileTrustState::VerifiedInstall &&
               dec.purpose == CspProfileV2::ProfilePurpose::ProductionOfficial &&
               dec.codeHashState == CspProfileV2::ProfileCodeHashState::NotConfigured &&
               (dec.allowedModuleScopeMask & CspProfileV2::kProfileScopeBrushLab) != 0 &&
               !dec.devOverrideUsed,
               "S02 M1 metadata accurate (NotConfigured not misreported as Verified)");
    }

    // M2: Expired / revision mismatch vs index.json -> REJECTED
    {
        const std::wstring caseDir = workDir + L"\\m2_expired_rev";
        const std::wstring instDir = caseDir + L"\\install\\profiles";
        CreateDirRecursive(instDir);
        const std::wstring profFile = instDir + L"\\" + wHostSha + L".json";
        WriteFileBytes(profFile, validRev5);
        std::string fileSha;
        Expect(BrushLabProfileV2::ComputeFileSha256Hex(profFile.c_str(), fileSha), "M2 sha256");
        // index expects revision 6 while file contains revision 5
        WriteFileBytes(instDir + L"\\index.json",
                       MakeIndexJson(hostSha, hostSha + ".json", validRev5.size(), fileSha, 6));

        BrushLabProfileV2::BrushLabRuntimeProfile prof{};
        BrushLabProfileV2::ProfileResolutionDecision dec{};
        Expect(!BrushLabProfileV2::ResolveStandaloneProfile(
                   instDir, L"", hostSha, false, okCodeHashFn, prof, dec),
               "S02 M2 revision mismatch rejected");
        Expect(!dec.usable && dec.status == CspProfileV2::ModuleStatus::GuardMismatch &&
               dec.reason == "install_rejected:index_revision_mismatch",
               "S02 M2 reason is install_rejected:index_revision_mismatch");
    }

    // M3: Tampered file digest (same size, 1-byte change) -> REJECTED
    {
        const std::wstring caseDir = workDir + L"\\m3_tampered_digest";
        const std::wstring instDir = caseDir + L"\\install\\profiles";
        CreateDirRecursive(instDir);
        const std::wstring profFile = instDir + L"\\" + wHostSha + L".json";
        std::string tampered = validRev5;
        const size_t pos = tampered.find("Synthetic Test Host");
        assert(pos != std::string::npos);
        tampered[pos] = 'X';
        WriteFileBytes(profFile, tampered);
        // index records original untouched fileSha
        std::wstring origTmp = caseDir + L"\\orig.json";
        WriteFileBytes(origTmp, validRev5);
        std::string origSha;
        Expect(BrushLabProfileV2::ComputeFileSha256Hex(origTmp.c_str(), origSha), "M3 orig sha");
        WriteFileBytes(instDir + L"\\index.json",
                       MakeIndexJson(hostSha, hostSha + ".json", validRev5.size(), origSha, 5));

        BrushLabProfileV2::BrushLabRuntimeProfile prof{};
        BrushLabProfileV2::ProfileResolutionDecision dec{};
        Expect(!BrushLabProfileV2::ResolveStandaloneProfile(
                   instDir, L"", hostSha, false, okCodeHashFn, prof, dec),
               "S02 M3 tampered digest rejected");
        Expect(dec.reason == "install_rejected:index_digest_mismatch",
               "S02 M3 reason is install_rejected:index_digest_mismatch");
    }

    // M4: Size mismatch -> REJECTED
    {
        const std::wstring caseDir = workDir + L"\\m4_size_mismatch";
        const std::wstring instDir = caseDir + L"\\install\\profiles";
        CreateDirRecursive(instDir);
        const std::wstring profFile = instDir + L"\\" + wHostSha + L".json";
        const std::string padded = validRev5 + "   ";
        WriteFileBytes(profFile, padded);
        std::string fileSha;
        Expect(BrushLabProfileV2::ComputeFileSha256Hex(profFile.c_str(), fileSha), "M4 sha");
        WriteFileBytes(instDir + L"\\index.json",
                       MakeIndexJson(hostSha, hostSha + ".json", validRev5.size(), fileSha, 5));

        BrushLabProfileV2::BrushLabRuntimeProfile prof{};
        BrushLabProfileV2::ProfileResolutionDecision dec{};
        Expect(!BrushLabProfileV2::ResolveStandaloneProfile(
                   instDir, L"", hostSha, false, okCodeHashFn, prof, dec),
               "S02 M4 size mismatch rejected");
        Expect(dec.reason == "install_rejected:index_size_mismatch",
               "S02 M4 reason is install_rejected:index_size_mismatch");
    }

    // M5: Missing index.json & corrupt index.json & corrupt profile JSON -> REJECTED
    {
        const std::wstring caseDir = workDir + L"\\m5_missing_corrupt";
        const std::wstring instDir = caseDir + L"\\install\\profiles";
        CreateDirRecursive(instDir);
        const std::wstring profFile = instDir + L"\\" + wHostSha + L".json";
        WriteFileBytes(profFile, validRev5);

        BrushLabProfileV2::BrushLabRuntimeProfile prof{};
        BrushLabProfileV2::ProfileResolutionDecision dec{};
        Expect(!BrushLabProfileV2::ResolveStandaloneProfile(
                   instDir, L"", hostSha, false, okCodeHashFn, prof, dec),
               "S02 M5 missing index.json rejected");
        Expect(dec.reason == "install_rejected:index_missing", "S02 M5 reason index_missing");

        WriteFileBytes(instDir + L"\\index.json", "{ broken json");
        Expect(!BrushLabProfileV2::ResolveStandaloneProfile(
                   instDir, L"", hostSha, false, okCodeHashFn, prof, dec),
               "S02 M5 corrupt index.json rejected");
        Expect(dec.reason == "install_rejected:index_corrupt", "S02 M5 reason index_corrupt");

        // Valid index for a different host SHA -> index_entry_missing
        WriteFileBytes(instDir + L"\\index.json",
                       MakeIndexJson(otherSha, otherSha + ".json", 123, goodCodeHash, 1));
        Expect(!BrushLabProfileV2::ResolveStandaloneProfile(
                   instDir, L"", hostSha, false, okCodeHashFn, prof, dec),
               "S02 M5 missing entry in index.json rejected");
        Expect(dec.reason == "install_rejected:index_entry_missing", "S02 M5 reason index_entry_missing");

        // Corrupted profile JSON
        WriteFileBytes(profFile, "{ \"schemaVersion\": 2, broken");
        Expect(!BrushLabProfileV2::ResolveStandaloneProfile(
                   instDir, L"", hostSha, false, okCodeHashFn, prof, dec),
               "S02 M5 corrupted profile JSON rejected");
        Expect(dec.reason.find("install_rejected:profile_json_invalid") == 0,
               "S02 M5 reason profile_json_invalid");
    }

    // M6: Unauthorized %LOCALAPPDATA%\CSPPlus\profiles\ (AppDataJson + auto_<sha>.json) blocked in production,
    //     and allowed ONLY when explicit dev override is enabled!
    {
        const std::wstring caseDir = workDir + L"\\m6_appdata_dev_override";
        const std::wstring instDir = caseDir + L"\\install\\profiles";
        const std::wstring appDir = caseDir + L"\\appdata";
        const std::wstring appProfDir = appDir + L"\\profiles";
        CreateDirRecursive(instDir);
        CreateDirRecursive(appProfDir);

        // Place unauthorized high-revision forceOverride AppDataJson + auto_<sha>.json
        WriteFileBytes(appProfDir + L"\\" + wHostSha + L".json", appDataRev9Force);
        WriteFileBytes(appProfDir + L"\\auto_" + wHostSha + L".json", "{\"source\":\"l2_semantic_auto\"}");

        // Sentinel check: off by default, enabled when ENABLE_DEV_PROFILE_OVERRIDE exists
        SetEnvironmentVariableW(L"CSPPLUS_ALLOW_DEV_PROFILE_OVERRIDE", nullptr);
        Expect(!BrushLabProfileV2::IsDevProfileOverrideEnabled(appDir),
               "S02 M6 dev override disabled by default");

        // Production with NO install profile: AppData & auto_*.json MUST be blocked
        BrushLabProfileV2::BrushLabRuntimeProfile prof{};
        BrushLabProfileV2::ProfileResolutionDecision dec{};
        Expect(!BrushLabProfileV2::ResolveStandaloneProfile(
                   instDir, appDir, hostSha, false, okCodeHashFn, prof, dec),
               "S02 M6 production blocks AppDataJson & auto_*.json when no verified install exists");
        bool sawAppBlocked = false, sawL2Blocked = false;
        for (const auto& d : dec.diagnostics) {
            if (d == "appdata_blocked_in_production") sawAppBlocked = true;
            if (d == "l2_scan_cache_blocked_in_production") sawL2Blocked = true;
        }
        Expect(sawAppBlocked && sawL2Blocked,
               "S02 M6 diagnostics explicitly record appdata_blocked & l2_scan_cache_blocked");

        // L2 TryResolveOrLoadLive also refuses in production (never touches auto_*.json)
        Expect(!BrushLabSemanticL2::TryResolveOrLoadLive(
                   reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)), hostSha),
               "S02 M6 L2 SemanticAutoResolver blocked in production");

        // Production WITH verified install rev 5: InstallJson wins, AppData rev 9 forceOverride ignored!
        const std::wstring instFile = instDir + L"\\" + wHostSha + L".json";
        WriteFileBytes(instFile, validRev5);
        std::string instSha;
        Expect(BrushLabProfileV2::ComputeFileSha256Hex(instFile.c_str(), instSha), "M6 inst sha");
        WriteFileBytes(instDir + L"\\index.json",
                       MakeIndexJson(hostSha, hostSha + ".json", validRev5.size(), instSha, 5));

        Expect(BrushLabProfileV2::ResolveStandaloneProfile(
                   instDir, appDir, hostSha, false, okCodeHashFn, prof, dec),
               "S02 M6 production accepts verified install rev 5 despite AppData rev 9 forceOverride");
        Expect(dec.source == CspProfileV2::ProfileSource::InstallJson &&
               prof.profileRevision == 5 &&
               dec.trustState == CspProfileV2::ProfileTrustState::VerifiedInstall &&
               !dec.devOverrideUsed,
               "S02 M6 production selects verified InstallJson rev 5, ignoring AppData forceOverride");

        // Enable sentinel file ENABLE_DEV_PROFILE_OVERRIDE
        const std::wstring sentinelPath = appDir + L"\\ENABLE_DEV_PROFILE_OVERRIDE";
        WriteFileBytes(sentinelPath, "1");
        Expect(BrushLabProfileV2::IsDevProfileOverrideEnabled(appDir),
               "S02 M6 sentinel ENABLE_DEV_PROFILE_OVERRIDE enables dev override");

        Expect(BrushLabProfileV2::ResolveStandaloneProfile(
                   instDir, appDir, hostSha, true, okCodeHashFn, prof, dec),
               "S02 M6 explicit dev override accepts AppDataJson rev 9");
        Expect(dec.source == CspProfileV2::ProfileSource::AppDataJson &&
               prof.profileRevision == 9 &&
               dec.trustState == CspProfileV2::ProfileTrustState::DevOverride &&
               dec.purpose == CspProfileV2::ProfilePurpose::DevOverride &&
               dec.devOverrideUsed,
               "S02 M6 dev override reports DevOverride trustState & purpose");

        DeleteFileW(sentinelPath.c_str());
        SetEnvironmentVariableW(L"CSPPLUS_ALLOW_DEV_PROFILE_OVERRIDE", L"1");
        Expect(BrushLabProfileV2::IsDevProfileOverrideEnabled(appDir),
               "S02 M6 env CSPPLUS_ALLOW_DEV_PROFILE_OVERRIDE=1 enables dev override");
        SetEnvironmentVariableW(L"CSPPLUS_ALLOW_DEV_PROFILE_OVERRIDE", nullptr);
    }

    // M7: Standalone .text codeSectionHash 3-state verification matrix
    {
        const std::wstring caseDir = workDir + L"\\m7_code_hash";
        const std::wstring instDir = caseDir + L"\\install\\profiles";
        CreateDirRecursive(instDir);
        const std::wstring instFile = instDir + L"\\" + wHostSha + L".json";
        WriteFileBytes(instFile, validRev5WithCodeHash);
        std::string fileSha;
        Expect(BrushLabProfileV2::ComputeFileSha256Hex(instFile.c_str(), fileSha), "M7 file sha");
        WriteFileBytes(instDir + L"\\index.json",
                       MakeIndexJson(hostSha, hostSha + ".json", validRev5WithCodeHash.size(), fileSha, 5));

        BrushLabProfileV2::BrushLabRuntimeProfile prof{};
        BrushLabProfileV2::ProfileResolutionDecision dec{};
        // Match -> Verified
        Expect(BrushLabProfileV2::ResolveStandaloneProfile(
                   instDir, L"", hostSha, false, okCodeHashFn, prof, dec),
               "S02 M7 matching codeSectionHash accepted");
        Expect(dec.codeHashState == CspProfileV2::ProfileCodeHashState::Verified &&
               prof.codeHashState == CspProfileV2::ProfileCodeHashState::Verified,
               "S02 M7 codeHashState == Verified");

        // Mismatch -> GuardMismatch
        Expect(!BrushLabProfileV2::ResolveStandaloneProfile(
                   instDir, L"", hostSha, false, mismatchCodeHashFn, prof, dec),
               "S02 M7 mismatching codeSectionHash rejected");
        Expect(dec.codeHashState == CspProfileV2::ProfileCodeHashState::Mismatch &&
               dec.status == CspProfileV2::ModuleStatus::GuardMismatch &&
               dec.reason == "code_hash_mismatch",
               "S02 M7 codeHashState == Mismatch");

        // ReadFailed -> GuardMismatch
        Expect(!BrushLabProfileV2::ResolveStandaloneProfile(
                   instDir, L"", hostSha, false, failCodeHashFn, prof, dec),
               "S02 M7 unreadable .text codeSectionHash rejected");
        Expect(dec.codeHashState == CspProfileV2::ProfileCodeHashState::ReadFailed &&
               dec.status == CspProfileV2::ModuleStatus::GuardMismatch &&
               dec.reason == "code_hash_read_failed",
               "S02 M7 codeHashState == ReadFailed");

        // Malformed codeSectionHash -> Mismatch
        Expect(BrushLabProfileV2::EvaluateCodeSectionHashState("not-a-sha256", okCodeHashFn) ==
               CspProfileV2::ProfileCodeHashState::Mismatch,
               "S02 M7 malformed codeSectionHash returns Mismatch");
    }

    // M8: Real repository profiles\index.json parse & verify smoke test (if repo root reachable)
    {
        wchar_t exePath[4096]{};
        GetModuleFileNameW(nullptr, exePath, static_cast<DWORD>(_countof(exePath)));
        std::wstring p(exePath);
        const size_t outPos = p.find(L"\\out\\");
        if (outPos != std::wstring::npos) {
            const std::wstring repoProfDir = p.substr(0, outPos) + L"\\profiles";
            const std::wstring idxFile = repoProfDir + L"\\index.json";
            if (GetFileAttributesW(idxFile.c_str()) != INVALID_FILE_ATTRIBUTES) {
                const std::string sha521 = "7bc7853a7d059cf523db43dafbf533db8b2c8904f79eec1a4096093a3552dab7";
                BrushLabProfileV2::BrushLabRuntimeProfile prof{};
                BrushLabProfileV2::ProfileResolutionDecision dec{};
                Expect(BrushLabProfileV2::ResolveStandaloneProfile(
                           repoProfDir, L"", sha521, false, okCodeHashFn, prof, dec),
                       "S02 M8 real repo profiles/index.json + CSP 5.2.1 profile verified");
                Expect(dec.trustState == CspProfileV2::ProfileTrustState::VerifiedInstall &&
                       dec.purpose == CspProfileV2::ProfilePurpose::ProductionOfficial &&
                       prof.profileRevision >= 5,
                       "S02 M8 real repo CSP 5.2.1 metadata VerifiedInstall");
            }
        }
    }
}

} // namespace

int main(int argc, char** argv) {
    assert(argc >= 2 && argv[1] && argv[1][0] != '\0');
    const int n = MultiByteToWideChar(CP_UTF8, 0, argv[1], -1, nullptr, 0);
    assert(n > 0);
    std::wstring workDir(static_cast<size_t>(n - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, argv[1], -1, workDir.data(), n);
    CreateDirRecursive(workDir);

    RunX01LocaleTests();
    RunX02SurrogateAndUtf8Tests();
    RunS02ProfileTrustMatrixTests(workDir);

    std::printf("[PASS] brush_profile_json_security_tests: %d X01/X02/S02 checks passed (0 failed)\n", gChecks);
    return 0;
}
