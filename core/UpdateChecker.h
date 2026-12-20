#pragma once
/*
 * UpdateChecker.h — Zero-Telemetry Manual Update Check & Native Dialog for CSPPlusCore.dll
 *
 * Security & Privacy Guarantees:
 *   - Strictly user-initiated only (never called on startup or timer).
 *   - Dynamically loads System32 winhttp.dll only when the user clicks Check for Updates.
 *   - HTTPS + TLS 1.2/1.3 only, manual redirect validation with strict host allowlist,
 *     zero cookies, zero telemetry parameters, 64 KiB response size cap.
 *   - Never downloads or executes binaries inside the host painting process; opens only
 *     strictly validated official GitHub Releases HTTPS URLs in the user's default browser.
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace UpdateChecker {

inline constexpr size_t kMaxFeedBytes = 65536u;
inline constexpr int kMaxRedirects = 5;

struct VersionTag {
    int year = 0;
    int week = 0;
    char suffix = '\0';
};

struct UpdateManifest {
    std::string version;
    std::string publishedAt;
    std::wstring releasePageUrl;
    std::string assetFileName;
    int64_t assetSize = 0;
    std::string assetSha256;
    std::vector<std::wstring> assetUrls;
    std::wstring notesZh;
    std::wstring notesEn;
    std::vector<std::string> supportedHostSha256;
};

enum class CheckStatus : int {
    UpToDate = 0,
    UpdateAvailable = 1,
    LocalNewer = 2,
    Failed = 3,
    Canceled = 4,
};

struct CheckResult {
    CheckStatus status = CheckStatus::Failed;
    std::string currentVersion;
    std::string latestVersion;
    std::string publishedAt;
    std::wstring releasePageUrl;
    std::wstring notesZh;
    std::wstring notesEn;
    std::wstring sourceFeedUrl;
    std::wstring errorDetail;
    bool currentHostKnown = false;
    bool currentHostSupportedInLatest = false;
};

using FetchFn = bool (*)(const std::wstring& url, std::string& outBody, std::wstring& outErr, void* userCtx);

bool ParseVersionTag(std::string_view text, VersionTag& out) noexcept;
int CompareVersionTags(const VersionTag& a, const VersionTag& b) noexcept;

bool IsAllowedFeedUrl(std::wstring_view url, bool allowLoopbackForTests = false) noexcept;
bool IsAllowedReleasePageUrl(std::wstring_view url) noexcept;

bool ParseUpdateManifestJson(std::string_view jsonUtf8, UpdateManifest& out, std::string* errOut = nullptr);

std::vector<std::wstring> DefaultFeedUrls();

CheckResult EvaluateEndpoints(
    const std::vector<std::wstring>& feedUrls,
    std::string_view currentVersion,
    std::string_view currentHostSha256,
    FetchFn fetcher,
    void* userCtx,
    bool allowLoopbackForTests = false);

// UI integration for 清漆层 menu (always invoked on host UI thread).
bool IsDialogOpen() noexcept;
void ShowUpdateDialog(HWND owner) noexcept;
void Shutdown() noexcept;

} // namespace UpdateChecker
