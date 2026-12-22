// Unit tests for core/UpdateChecker (version comparison, URL security allowlist,
// strict latest.json parsing, endpoint fallback, host hash matching, cancellation).
#include "UpdateChecker.h"
#include "CspPlusVersion.h"
#include "TestAssert.h"

#include <cstdio>
#include <map>
#include <string>
#include <vector>

void CspIdleLog(const char*) {}

namespace {

const char* kValidManifestJson = R"json({
  "schemaVersion": 1,
  "channel": "stable",
  "version": "1.1.0",
  "publishedAt": "2026-12-25T10:00:00Z",
  "releasePageUrl": "https://github.com/FinderBGG/csp-tool-plus/releases/tag/v1.1.0",
  "asset": {
    "fileName": "CSP Tool PLUS-1.1.0-Setup.exe",
    "size": 4684288,
    "sha256": "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
    "urls": [
      "https://github.com/FinderBGG/csp-tool-plus/releases/download/v1.1.0/CSP.Tool.PLUS-1.1.0-Setup.exe"
    ]
  },
  "notes": {
    "zh-CN": "常规兼容性与性能优化。",
    "en-US": "Compatibility and performance improvements."
  },
  "supportedHostSha256": [
    "7bc7853a7d059cf523db43dafbf533db8b2c8904f79eec1a4096093a3552dab7",
    "818f40a8ac56e0cb21ce4c1a58baa9c217f6ee4494ae15813ca61be23b5185ab"
  ]
})json";

struct MockHttpCtx {
    std::map<std::wstring, std::string> responses;
    std::map<std::wstring, std::wstring> errors;
    std::vector<std::wstring> calls;
};

bool MockFetch(const std::wstring& url, std::string& outBody, std::wstring& outErr, void* userCtx) {
    auto* ctx = static_cast<MockHttpCtx*>(userCtx);
    ctx->calls.push_back(url);
    auto it = ctx->responses.find(url);
    if (it != ctx->responses.end()) {
        outBody = it->second;
        return true;
    }
    auto eit = ctx->errors.find(url);
    outErr = (eit != ctx->errors.end()) ? eit->second : L"HTTP 404";
    return false;
}

} // namespace

int main() {
    using namespace UpdateChecker;

    // 1. Version tag parsing & comparison (SemVer MAJOR.MINOR.PATCH)
    {
        VersionTag a{}, b{}, c{}, d{}, e{};
        CSPPLUS_REQUIRE(ParseVersionTag("1.0.0", a));
        CSPPLUS_REQUIRE(a.major == 1 && a.minor == 0 && a.patch == 0);
        CSPPLUS_REQUIRE(ParseVersionTag("1.1.0", b));
        CSPPLUS_REQUIRE(ParseVersionTag("2.0.0", c));
        CSPPLUS_REQUIRE(ParseVersionTag("0.9.5", d));
        CSPPLUS_REQUIRE(ParseVersionTag("1.10.0", e));

        CSPPLUS_REQUIRE(CompareVersionTags(d, a) < 0);
        CSPPLUS_REQUIRE(CompareVersionTags(a, a) == 0);
        CSPPLUS_REQUIRE(CompareVersionTags(a, b) < 0);
        CSPPLUS_REQUIRE(CompareVersionTags(b, e) < 0);
        CSPPLUS_REQUIRE(CompareVersionTags(e, c) < 0);
        CSPPLUS_REQUIRE(CompareVersionTags(c, a) > 0);

        VersionTag bad{};
        CSPPLUS_REQUIRE(!ParseVersionTag("", bad));
        CSPPLUS_REQUIRE(!ParseVersionTag("v1.0.0", bad));
        CSPPLUS_REQUIRE(!ParseVersionTag("1.0", bad));
        CSPPLUS_REQUIRE(!ParseVersionTag("1.0.0.0", bad));
        CSPPLUS_REQUIRE(!ParseVersionTag("01.0.0", bad));
        CSPPLUS_REQUIRE(!ParseVersionTag("1.00.0", bad));
        CSPPLUS_REQUIRE(!ParseVersionTag("1.0.0-beta", bad));
        CSPPLUS_REQUIRE(!ParseVersionTag("65536.0.0", bad));
        CSPPLUS_REQUIRE(!ParseVersionTag("26w51c", bad));
    }

    // 2. Feed URL & Release Page URL allowlist security checks
    {
        CSPPLUS_REQUIRE(IsAllowedFeedUrl(CSPPLUS_UPDATE_FEED_PRIMARY_W));
        CSPPLUS_REQUIRE(IsAllowedFeedUrl(CSPPLUS_UPDATE_FEED_FALLBACK_W));
        CSPPLUS_REQUIRE(IsAllowedFeedUrl(L"https://objects.githubusercontent.com/github-production-release-asset-2e65be/123?X-Amz-Signature=abc"));
        CSPPLUS_REQUIRE(IsAllowedFeedUrl(L"https://release-assets.githubusercontent.com/github-production-release-asset/123?sig=ok"));

        // Reject HTTP downgrade, untrusted domains, spoofed subdomains, wrong repo, credentials, telemetry queries
        CSPPLUS_REQUIRE(!IsAllowedFeedUrl(L"http://github.com/FinderBGG/csp-tool-plus/releases/latest/download/latest.json"));
        CSPPLUS_REQUIRE(!IsAllowedFeedUrl(L"http://finderbgg.github.io/csp-tool-plus/latest.json"));
        CSPPLUS_REQUIRE(!IsAllowedFeedUrl(L"https://evil.example/csp-tool-plus/latest.json"));
        CSPPLUS_REQUIRE(!IsAllowedFeedUrl(L"https://github.com.evil.example/FinderBGG/csp-tool-plus/releases/latest/download/latest.json"));
        CSPPLUS_REQUIRE(!IsAllowedFeedUrl(L"https://github.com/OtherUser/other-repo/releases/latest/download/latest.json"));
        CSPPLUS_REQUIRE(!IsAllowedFeedUrl(L"https://user@github.com/FinderBGG/csp-tool-plus/releases/latest/download/latest.json"));
        CSPPLUS_REQUIRE(!IsAllowedFeedUrl(L"https://finderbgg.github.io/csp-tool-plus/latest.json?uid=123"));
        CSPPLUS_REQUIRE(!IsAllowedFeedUrl(L"http://127.0.0.1:8080/latest.json", false));
        CSPPLUS_REQUIRE(IsAllowedFeedUrl(L"http://127.0.0.1:8080/latest.json", true));

        // Release page URL validation (protects ShellExecuteW)
        CSPPLUS_REQUIRE(IsAllowedReleasePageUrl(CSPPLUS_RELEASES_URL_W));
        CSPPLUS_REQUIRE(IsAllowedReleasePageUrl(L"https://github.com/FinderBGG/csp-tool-plus/releases/tag/v1.1.0"));
        CSPPLUS_REQUIRE(!IsAllowedReleasePageUrl(L"http://github.com/FinderBGG/csp-tool-plus/releases"));
        CSPPLUS_REQUIRE(!IsAllowedReleasePageUrl(L"file:///C:/Windows/System32/cmd.exe"));
        CSPPLUS_REQUIRE(!IsAllowedReleasePageUrl(L"https://evil.example/releases"));
        CSPPLUS_REQUIRE(!IsAllowedReleasePageUrl(L"https://github.com/FinderBGG/csp-tool-plus/releases?q=1"));
        CSPPLUS_REQUIRE(!IsAllowedReleasePageUrl(L"https://github.com/FinderBGG/csp-tool-plus/releases \"--arg\""));
    }

    // 3. Strict manifest JSON parsing & rejection of malformed/malicious payloads
    {
        UpdateManifest mf{};
        std::string err;
        CSPPLUS_REQUIRE(ParseUpdateManifestJson(kValidManifestJson, mf, &err));
        CSPPLUS_REQUIRE(mf.version == "1.1.0");
        CSPPLUS_REQUIRE(mf.publishedAt == "2026-12-25T10:00:00Z");
        CSPPLUS_REQUIRE(mf.assetFileName == "CSP Tool PLUS-1.1.0-Setup.exe");
        CSPPLUS_REQUIRE(mf.assetSize == 4684288);
        CSPPLUS_REQUIRE(mf.assetSha256 == "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
        CSPPLUS_REQUIRE(mf.assetUrls.size() == 1);
        CSPPLUS_REQUIRE(mf.notesZh == L"常规兼容性与性能优化。");
        CSPPLUS_REQUIRE(mf.notesEn == L"Compatibility and performance improvements.");
        CSPPLUS_REQUIRE(mf.supportedHostSha256.size() == 2);

        // Reject oversized body
        std::string huge(kMaxFeedBytes + 16, ' ');
        CSPPLUS_REQUIRE(!ParseUpdateManifestJson(huge, mf, &err));

        // Reject untrusted releasePageUrl
        std::string badReleasePage = kValidManifestJson;
        const size_t p1 = badReleasePage.find("https://github.com/FinderBGG/csp-tool-plus/releases/tag/v1.1.0");
        CSPPLUS_REQUIRE(p1 != std::string::npos);
        badReleasePage.replace(p1, 62, "https://evil.example/phish");
        CSPPLUS_REQUIRE(!ParseUpdateManifestJson(badReleasePage, mf, &err));

        // Reject path traversal in asset.fileName
        std::string badFile = kValidManifestJson;
        const size_t p2 = badFile.find("CSP Tool PLUS-1.1.0-Setup.exe");
        CSPPLUS_REQUIRE(p2 != std::string::npos);
        badFile.replace(p2, 29, "../evil-Setup.exe");
        CSPPLUS_REQUIRE(!ParseUpdateManifestJson(badFile, mf, &err));

        // Reject wrong schemaVersion
        std::string badSchema = kValidManifestJson;
        const size_t p3 = badSchema.find("\"schemaVersion\": 1");
        CSPPLUS_REQUIRE(p3 != std::string::npos);
        badSchema.replace(p3, 18, "\"schemaVersion\": 9");
        CSPPLUS_REQUIRE(!ParseUpdateManifestJson(badSchema, mf, &err));

        // Reject non-HTTPS asset URL
        std::string httpAsset = kValidManifestJson;
        const size_t p4 = httpAsset.find("https://github.com/FinderBGG/csp-tool-plus/releases/download/");
        CSPPLUS_REQUIRE(p4 != std::string::npos);
        httpAsset.replace(p4, 5, "http:");
        CSPPLUS_REQUIRE(!ParseUpdateManifestJson(httpAsset, mf, &err));
    }

    // 4. Endpoint evaluation: UpdateAvailable, UpToDate, LocalNewer, Fallback, Blocked, Canceled
    {
        const auto feeds = DefaultFeedUrls();
        CSPPLUS_REQUIRE(feeds.size() == 2);

        // Primary fails -> falls back to secondary GitHub Pages endpoint & succeeds!
        MockHttpCtx ctx{};
        ctx.errors[feeds[0]] = L"WinHTTP error 12002";
        ctx.responses[feeds[1]] = kValidManifestJson;

        CheckResult r = EvaluateEndpoints(
            feeds,
            "1.0.0",
            "7bc7853a7d059cf523db43dafbf533db8b2c8904f79eec1a4096093a3552dab7",
            &MockFetch,
            &ctx);
        CSPPLUS_REQUIRE(r.status == CheckStatus::UpdateAvailable);
        CSPPLUS_REQUIRE(r.latestVersion == "1.1.0");
        CSPPLUS_REQUIRE(r.sourceFeedUrl == feeds[1]);
        CSPPLUS_REQUIRE(r.currentHostKnown && r.currentHostSupportedInLatest);
        CSPPLUS_REQUIRE(ctx.calls.size() == 2);

        // UpToDate when current == 1.1.0, and unknown host SHA reports supported=false
        ctx.calls.clear();
        r = EvaluateEndpoints(
            feeds,
            "1.1.0",
            "0000000000000000000000000000000000000000000000000000000000000000",
            &MockFetch,
            &ctx);
        CSPPLUS_REQUIRE(r.status == CheckStatus::UpToDate);
        CSPPLUS_REQUIRE(r.currentHostKnown && !r.currentHostSupportedInLatest);

        // LocalNewer when current == 2.0.0 > 1.1.0
        r = EvaluateEndpoints(feeds, "2.0.0", "", &MockFetch, &ctx);
        CSPPLUS_REQUIRE(r.status == CheckStatus::LocalNewer);
        CSPPLUS_REQUIRE(!r.currentHostKnown);

        // Untrusted feed is blocked BEFORE calling fetcher
        ctx.calls.clear();
        r = EvaluateEndpoints({L"https://evil.example/latest.json"}, "1.0.0", "", &MockFetch, &ctx);
        CSPPLUS_REQUIRE(r.status == CheckStatus::Failed);
        CSPPLUS_REQUIRE(ctx.calls.empty());
        CSPPLUS_REQUIRE(r.releasePageUrl == CSPPLUS_RELEASES_URL_W);

        // Canceled stops immediately without trying fallback
        ctx.calls.clear();
        ctx.errors[feeds[0]] = L"Canceled";
        r = EvaluateEndpoints(feeds, "1.0.0", "", &MockFetch, &ctx);
        CSPPLUS_REQUIRE(r.status == CheckStatus::Canceled);
        CSPPLUS_REQUIRE(ctx.calls.size() == 1);
    }

    // 5. Launcher-style palette & multi-DPI zero-overlap / zero-clipping layout verification
    {
        const auto dark = GetLauncherPalette(true);
        const auto light = GetLauncherPalette(false);
        CSPPLUS_REQUIRE(dark.isDark && !light.isDark);
        CSPPLUS_REQUIRE(dark.windowBg == RGB(0x21, 0x21, 0x21));
        CSPPLUS_REQUIRE(light.windowBg == RGB(0xF2, 0xF2, 0xF2));
        CSPPLUS_REQUIRE(dark.textPrimary != dark.cardBg && light.textPrimary != light.cardBg);
        CSPPLUS_REQUIRE(dark.accent == RGB(0x21, 0x96, 0xF3));
        CSPPLUS_REQUIRE(!IsDialogOpen());

        HDC dc = CreateCompatibleDC(nullptr);
        CSPPLUS_REQUIRE(dc != nullptr);
        for (UINT dpi : { 96u, 120u, 144u, 192u, 240u }) {
            for (bool checking : { true, false }) {
                const auto lay = ComputeDialogLayout(dpi, !checking, !checking, checking);
                CSPPLUS_REQUIRE(lay.winW > 0 && lay.winH > 0 && lay.cornerRadius >= 10);
                CSPPLUS_REQUIRE(lay.headerRc.right == lay.winW && lay.headerRc.bottom > 0);
                CSPPLUS_REQUIRE(lay.iconRc.right < lay.titleRc.left && lay.titleRc.right < lay.closeBtnRc.left);
                CSPPLUS_REQUIRE(lay.closeBtnRc.right < lay.winW && lay.closeBtnRc.bottom <= lay.headerRc.bottom);
                CSPPLUS_REQUIRE(lay.cardRc.top > lay.headerRc.bottom && lay.cardRc.bottom < lay.footerDividerRc.top);
                CSPPLUS_REQUIRE(lay.headlineRc.right < lay.badgeRc.left && lay.badgeRc.right <= lay.cardRc.right);
                CSPPLUS_REQUIRE(lay.metaRc.top > lay.headlineRc.bottom);
                if (checking) {
                    CSPPLUS_REQUIRE(lay.progressRc.bottom > lay.progressRc.top);
                    CSPPLUS_REQUIRE(lay.notesTitleRc.top > lay.progressRc.bottom);
                } else {
                    CSPPLUS_REQUIRE(lay.progressRc.bottom == lay.progressRc.top);
                    CSPPLUS_REQUIRE(lay.notesTitleRc.top > lay.metaRc.bottom);
                    CSPPLUS_REQUIRE(lay.retryBtnRc.right < lay.openBtnRc.left);
                    CSPPLUS_REQUIRE(lay.openBtnRc.right < lay.closeActionBtnRc.left);
                }
                CSPPLUS_REQUIRE(lay.notesFrameRc.top > lay.notesTitleRc.bottom && lay.notesFrameRc.bottom < lay.cardRc.bottom);
                CSPPLUS_REQUIRE(lay.notesEditRc.left > lay.notesFrameRc.left && lay.notesEditRc.right < lay.notesFrameRc.right);
                CSPPLUS_REQUIRE(lay.notesEditRc.top > lay.notesFrameRc.top && lay.notesEditRc.bottom < lay.notesFrameRc.bottom);
                CSPPLUS_REQUIRE(lay.closeActionBtnRc.top > lay.footerDividerRc.bottom && lay.closeActionBtnRc.bottom < lay.winH);
            }

            // Verify both Chinese and English button & badge labels fit cleanly inside their pills
            const auto doneLay = ComputeDialogLayout(dpi, true, true, false);
            for (const wchar_t* face : { L"Microsoft YaHei UI", L"Segoe UI" }) {
                HFONT btnFont = CreateFontW(-MulDiv(13, static_cast<int>(dpi), 96), 0, 0, 0, FW_SEMIBOLD,
                                            FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                            CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, face);
                HFONT badgeFont = CreateFontW(-MulDiv(11, static_cast<int>(dpi), 96), 0, 0, 0, FW_SEMIBOLD,
                                              FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                              CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, face);
                CSPPLUS_REQUIRE(btnFont && badgeFont);
                HGDIOBJ oldF = SelectObject(dc, btnFont);
                for (const wchar_t* s : { L"前往发布页下载", L"Open Release Page", L"手动打开发布页", L"Open Releases Page" }) {
                    SIZE sz{};
                    CSPPLUS_REQUIRE(GetTextExtentPoint32W(dc, s, lstrlenW(s), &sz));
                    CSPPLUS_REQUIRE(sz.cx + MulDiv(16, static_cast<int>(dpi), 96) <= (doneLay.openBtnRc.right - doneLay.openBtnRc.left));
                }
                for (const wchar_t* s : { L"重新检查", L"Check Again" }) {
                    SIZE sz{};
                    CSPPLUS_REQUIRE(GetTextExtentPoint32W(dc, s, lstrlenW(s), &sz));
                    CSPPLUS_REQUIRE(sz.cx + MulDiv(16, static_cast<int>(dpi), 96) <= (doneLay.retryBtnRc.right - doneLay.retryBtnRc.left));
                }
                for (const wchar_t* s : { L"关闭", L"取消", L"Close", L"Cancel" }) {
                    SIZE sz{};
                    CSPPLUS_REQUIRE(GetTextExtentPoint32W(dc, s, lstrlenW(s), &sz));
                    CSPPLUS_REQUIRE(sz.cx + MulDiv(16, static_cast<int>(dpi), 96) <= (doneLay.closeActionBtnRc.right - doneLay.closeActionBtnRc.left));
                }
                SelectObject(dc, badgeFont);
                for (const wchar_t* s : { L"正在检查", L"发现新版本", L"已是最新", L"Checking", L"Update Ready", L"Up to Date", L"Check Failed" }) {
                    SIZE sz{};
                    CSPPLUS_REQUIRE(GetTextExtentPoint32W(dc, s, lstrlenW(s), &sz));
                    CSPPLUS_REQUIRE(sz.cx + MulDiv(26, static_cast<int>(dpi), 96) <= (doneLay.badgeRc.right - doneLay.badgeRc.left));
                }
                SelectObject(dc, oldF);
                DeleteObject(btnFont);
                DeleteObject(badgeFont);
            }
        }
        DeleteDC(dc);
    }

    std::printf("update_checker_tests: PASS\n");
    return 0;
}
