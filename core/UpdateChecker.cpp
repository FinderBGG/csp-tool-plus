/*
 * UpdateChecker.cpp — Manual Update Check (Dynamic WinHTTP) & Host-Themed Win32 Dialog
 */

#include "UpdateChecker.h"

#include "CspPlusCoreApi.h"
#include "CspPlusVersion.h"
#include "HostProfileV2Loader.h"

#include <dwmapi.h>
#include <shellapi.h>
#include <uxtheme.h>
#include <winhttp.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <memory>
#include <string>
#include <vector>

namespace UpdateChecker {
namespace {

constexpr UINT kWmUpdateCheckComplete = WM_APP + 0x41u;
constexpr int kCtrlStatus = 1001;
constexpr int kCtrlMeta = 1002;
constexpr int kCtrlNotes = 1003;
constexpr int kCtrlOpenBtn = 1004;
constexpr int kCtrlCloseBtn = 1005;
constexpr wchar_t kDialogClassName[] = L"CSPToolPLUS.UpdateCheckDialog.1";

// WinHTTP optional constants for older SDK compatibility
#ifndef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
#define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY 4
#endif
#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 0x00000800
#endif
#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3 0x00002000
#endif
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

std::atomic<bool> gDialogOpen{false};
std::atomic<bool> gShuttingDown{false};

bool IsAsciiLowerHex64(std::string_view s) noexcept {
    if (s.size() != 64u) return false;
    for (char c : s) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

std::wstring Utf8ToWide(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), out.data(), n) <= 0) {
        return {};
    }
    return out;
}

std::string ToLowerAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

std::wstring ToLowerWideAscii(std::wstring_view s) {
    std::wstring out(s);
    for (wchar_t& c : out) {
        if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
    }
    return out;
}

bool ContainsUnsafeUrlChars(std::wstring_view url) noexcept {
    if (url.empty() || url.size() > 1024u) return true;
    for (wchar_t c : url) {
        if (c <= 0x20u || c >= 0x7Fu || c == L'"' || c == L'<' || c == L'>' || c == L'\\') {
            return true;
        }
    }
    return false;
}

struct ParsedUrl {
    bool isHttps = false;
    std::wstring hostLower;
    INTERNET_PORT port = 0;
    std::wstring path;
    bool hasQueryOrFragment = false;
};

bool ParseSimpleUrl(std::wstring_view url, ParsedUrl& out) noexcept {
    out = {};
    if (ContainsUnsafeUrlChars(url)) return false;

    size_t pos = 0;
    if (url.size() > 8u && _wcsnicmp(url.data(), L"https://", 8) == 0) {
        out.isHttps = true;
        out.port = INTERNET_DEFAULT_HTTPS_PORT;
        pos = 8u;
    } else if (url.size() > 7u && _wcsnicmp(url.data(), L"http://", 7) == 0) {
        out.isHttps = false;
        out.port = INTERNET_DEFAULT_HTTP_PORT;
        pos = 7u;
    } else {
        return false;
    }

    const size_t slash = url.find(L'/', pos);
    const std::wstring_view authority = (slash == std::wstring_view::npos)
        ? url.substr(pos)
        : url.substr(pos, slash - pos);
    if (authority.empty() || authority.find(L'@') != std::wstring_view::npos) {
        return false;
    }

    const size_t colon = authority.rfind(L':');
    std::wstring_view hostPart = authority;
    if (colon != std::wstring_view::npos) {
        hostPart = authority.substr(0, colon);
        const std::wstring_view portStr = authority.substr(colon + 1u);
        if (portStr.empty() || portStr.size() > 5u) return false;
        unsigned long portNum = 0;
        for (wchar_t c : portStr) {
            if (c < L'0' || c > L'9') return false;
            portNum = portNum * 10u + static_cast<unsigned long>(c - L'0');
        }
        if (portNum == 0 || portNum > 65535u) return false;
        out.port = static_cast<INTERNET_PORT>(portNum);
    }
    if (hostPart.empty()) return false;
    out.hostLower = ToLowerWideAscii(hostPart);

    const std::wstring_view rest = (slash == std::wstring_view::npos) ? std::wstring_view(L"/") : url.substr(slash);
    if (rest.find(L'?') != std::wstring_view::npos || rest.find(L'#') != std::wstring_view::npos) {
        out.hasQueryOrFragment = true;
    }
    out.path = std::wstring(rest);
    return true;
}

bool StartsWithCaseInsensitive(std::wstring_view text, std::wstring_view prefix) noexcept {
    if (text.size() < prefix.size()) return false;
    return _wcsnicmp(text.data(), prefix.data(), prefix.size()) == 0;
}

// Dynamic WinHTTP API table (loaded on-demand from System32 only when user triggers Check for Updates).
struct WinHttpApi {
    HMODULE mod = nullptr;
    decltype(&WinHttpOpen) open = nullptr;
    decltype(&WinHttpSetTimeouts) setTimeouts = nullptr;
    decltype(&WinHttpSetOption) setOption = nullptr;
    decltype(&WinHttpConnect) connect = nullptr;
    decltype(&WinHttpOpenRequest) openRequest = nullptr;
    decltype(&WinHttpSendRequest) sendRequest = nullptr;
    decltype(&WinHttpReceiveResponse) receiveResponse = nullptr;
    decltype(&WinHttpQueryHeaders) queryHeaders = nullptr;
    decltype(&WinHttpQueryDataAvailable) queryDataAvailable = nullptr;
    decltype(&WinHttpReadData) readData = nullptr;
    decltype(&WinHttpCloseHandle) closeHandle = nullptr;

    bool Load() noexcept {
        mod = LoadLibraryExW(L"winhttp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!mod) return false;
        open = reinterpret_cast<decltype(open)>(GetProcAddress(mod, "WinHttpOpen"));
        setTimeouts = reinterpret_cast<decltype(setTimeouts)>(GetProcAddress(mod, "WinHttpSetTimeouts"));
        setOption = reinterpret_cast<decltype(setOption)>(GetProcAddress(mod, "WinHttpSetOption"));
        connect = reinterpret_cast<decltype(connect)>(GetProcAddress(mod, "WinHttpConnect"));
        openRequest = reinterpret_cast<decltype(openRequest)>(GetProcAddress(mod, "WinHttpOpenRequest"));
        sendRequest = reinterpret_cast<decltype(sendRequest)>(GetProcAddress(mod, "WinHttpSendRequest"));
        receiveResponse = reinterpret_cast<decltype(receiveResponse)>(GetProcAddress(mod, "WinHttpReceiveResponse"));
        queryHeaders = reinterpret_cast<decltype(queryHeaders)>(GetProcAddress(mod, "WinHttpQueryHeaders"));
        queryDataAvailable = reinterpret_cast<decltype(queryDataAvailable)>(GetProcAddress(mod, "WinHttpQueryDataAvailable"));
        readData = reinterpret_cast<decltype(readData)>(GetProcAddress(mod, "WinHttpReadData"));
        closeHandle = reinterpret_cast<decltype(closeHandle)>(GetProcAddress(mod, "WinHttpCloseHandle"));
        return open && setTimeouts && setOption && connect && openRequest &&
               sendRequest && receiveResponse && queryHeaders &&
               queryDataAvailable && readData && closeHandle;
    }

    ~WinHttpApi() {
        if (mod) {
            FreeLibrary(mod);
            mod = nullptr;
        }
    }
};

std::wstring NormalizeCrLf(std::wstring_view s) {
    std::wstring out;
    out.reserve(s.size() + 16u);
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'\r') {
            out.push_back(L'\r');
            if (i + 1u < s.size() && s[i + 1u] == L'\n') {
                out.push_back(L'\n');
                ++i;
            } else {
                out.push_back(L'\n');
            }
        } else if (s[i] == L'\n') {
            out.push_back(L'\r');
            out.push_back(L'\n');
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

struct CancelContext {
    SRWLOCK lock = SRWLOCK_INIT;
    std::atomic<bool> canceled{false};
    HINTERNET hSession = nullptr;
    HINTERNET hConnect = nullptr;
    HINTERNET hRequest = nullptr;
    std::shared_ptr<WinHttpApi> api;

    void AttachApi(const std::shared_ptr<WinHttpApi>& a) noexcept {
        AcquireSRWLockExclusive(&lock);
        api = a;
        ReleaseSRWLockExclusive(&lock);
    }

    void DetachApi() noexcept {
        std::shared_ptr<WinHttpApi> drop;
        AcquireSRWLockExclusive(&lock);
        drop = std::move(api);
        ReleaseSRWLockExclusive(&lock);
    }

    void Cancel() noexcept {
        canceled.store(true, std::memory_order_release);
        std::shared_ptr<WinHttpApi> apiRef;
        AcquireSRWLockExclusive(&lock);
        apiRef = api;
        HINTERNET r = hRequest; hRequest = nullptr;
        HINTERNET c = hConnect; hConnect = nullptr;
        HINTERNET s = hSession; hSession = nullptr;
        ReleaseSRWLockExclusive(&lock);
        if (apiRef && apiRef->closeHandle) {
            if (r) apiRef->closeHandle(r);
            if (c) apiRef->closeHandle(c);
            if (s) apiRef->closeHandle(s);
        }
    }

    void SetHandle(HINTERNET& slot, HINTERNET value) noexcept {
        AcquireSRWLockExclusive(&lock);
        slot = value;
        ReleaseSRWLockExclusive(&lock);
    }

    void CloseHandleSlot(HINTERNET& slot) noexcept {
        std::shared_ptr<WinHttpApi> apiRef;
        AcquireSRWLockExclusive(&lock);
        apiRef = api;
        HINTERNET h = slot;
        slot = nullptr;
        ReleaseSRWLockExclusive(&lock);
        if (apiRef && apiRef->closeHandle && h) apiRef->closeHandle(h);
    }
};

std::wstring FormatWin32Err(DWORD err) {
    wchar_t buf[64]{};
    _snwprintf_s(buf, _TRUNCATE, L"WinHTTP error %lu", static_cast<unsigned long>(err));
    return buf;
}

bool FetchUrlWithWinHttp(const std::wstring& startUrl, std::string& outBody, std::wstring& outErr, void* userCtx) {
    outBody.clear();
    outErr.clear();
    auto* cancel = static_cast<CancelContext*>(userCtx);
    if ((cancel && cancel->canceled.load(std::memory_order_acquire)) || gShuttingDown.load(std::memory_order_acquire)) {
        outErr = L"Canceled";
        return false;
    }

    auto api = std::make_shared<WinHttpApi>();
    if (!api->Load()) {
        outErr = L"winhttp.dll unavailable";
        return false;
    }
    if (cancel) cancel->AttachApi(api);

    const std::wstring userAgent = L"CSPToolPLUS-Updater/" CSPPLUS_PRODUCT_VERSION_W;
    HINTERNET hSession = api->open(
        userAgent.c_str(),
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0);
    if (!hSession) {
        hSession = api->open(
            userAgent.c_str(),
            WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
            WINHTTP_NO_PROXY_NAME,
            WINHTTP_NO_PROXY_BYPASS,
            0);
    }
    if (!hSession) {
        outErr = FormatWin32Err(GetLastError());
        if (cancel) cancel->DetachApi();
        return false;
    }
    if (cancel) cancel->SetHandle(cancel->hSession, hSession);

    api->setTimeouts(hSession, 6000, 6000, 6000, 8000);

    DWORD tlsFlags = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!api->setOption(hSession, WINHTTP_OPTION_SECURE_PROTOCOLS, &tlsFlags, sizeof(tlsFlags))) {
        tlsFlags = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        api->setOption(hSession, WINHTTP_OPTION_SECURE_PROTOCOLS, &tlsFlags, sizeof(tlsFlags));
    }

    std::wstring currentUrl = startUrl;
    bool ok = false;
    for (int hop = 0; hop <= kMaxRedirects; ++hop) {
        if ((cancel && cancel->canceled.load(std::memory_order_acquire)) || gShuttingDown.load(std::memory_order_acquire)) {
            outErr = L"Canceled";
            break;
        }
        if (!IsAllowedFeedUrl(currentUrl, false)) {
            outErr = L"Rejected untrusted redirect or non-HTTPS URL";
            break;
        }
        ParsedUrl parsed{};
        if (!ParseSimpleUrl(currentUrl, parsed) || !parsed.isHttps) {
            outErr = L"Malformed HTTPS URL";
            break;
        }

        HINTERNET hConnect = api->connect(hSession, parsed.hostLower.c_str(), parsed.port, 0);
        if (!hConnect) {
            outErr = FormatWin32Err(GetLastError());
            break;
        }
        if (cancel) cancel->SetHandle(cancel->hConnect, hConnect);

        LPCWSTR acceptTypes[] = { L"application/json", L"*/*", nullptr };
        HINTERNET hRequest = api->openRequest(
            hConnect,
            L"GET",
            parsed.path.c_str(),
            nullptr,
            WINHTTP_NO_REFERER,
            acceptTypes,
            WINHTTP_FLAG_SECURE | WINHTTP_FLAG_REFRESH);
        if (!hRequest) {
            outErr = FormatWin32Err(GetLastError());
            if (cancel) cancel->CloseHandleSlot(cancel->hConnect);
            else api->closeHandle(hConnect);
            break;
        }
        if (cancel) cancel->SetHandle(cancel->hRequest, hRequest);

        // Enforce manual redirect inspection, zero cookies, zero silent auth.
        DWORD disableFeat = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
        api->setOption(hRequest, WINHTTP_OPTION_DISABLE_FEATURE, &disableFeat, sizeof(disableFeat));

        const wchar_t* extraHeaders = L"Accept: application/json\r\nCache-Control: no-cache\r\n";
        const BOOL sent = api->sendRequest(hRequest, extraHeaders, static_cast<DWORD>(-1L), WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
        const BOOL recvd = sent ? api->receiveResponse(hRequest, nullptr) : FALSE;
        if (!sent || !recvd) {
            const DWORD err = GetLastError();
            outErr = (cancel && cancel->canceled.load(std::memory_order_acquire)) ? L"Canceled" : FormatWin32Err(err);
            if (cancel) {
                cancel->CloseHandleSlot(cancel->hRequest);
                cancel->CloseHandleSlot(cancel->hConnect);
            } else {
                api->closeHandle(hRequest);
                api->closeHandle(hConnect);
            }
            break;
        }

        DWORD statusCode = 0;
        DWORD statusLen = sizeof(statusCode);
        if (!api->queryHeaders(
                hRequest,
                WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX,
                &statusCode,
                &statusLen,
                WINHTTP_NO_HEADER_INDEX)) {
            outErr = FormatWin32Err(GetLastError());
            if (cancel) {
                cancel->CloseHandleSlot(cancel->hRequest);
                cancel->CloseHandleSlot(cancel->hConnect);
            } else {
                api->closeHandle(hRequest);
                api->closeHandle(hConnect);
            }
            break;
        }

        if (statusCode == 301 || statusCode == 302 || statusCode == 303 || statusCode == 307 || statusCode == 308) {
            DWORD locBytes = 0;
            api->queryHeaders(hRequest, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &locBytes, WINHTTP_NO_HEADER_INDEX);
            std::wstring nextUrl;
            if (GetLastError() == ERROR_INSUFFICIENT_BUFFER && locBytes >= sizeof(wchar_t) && locBytes <= 4096u) {
                std::wstring buf(locBytes / sizeof(wchar_t) + 1u, L'\0');
                if (api->queryHeaders(hRequest, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, buf.data(), &locBytes, WINHTTP_NO_HEADER_INDEX)) {
                    buf.resize(wcsnlen(buf.c_str(), buf.size()));
                    nextUrl = std::move(buf);
                }
            }
            if (cancel) {
                cancel->CloseHandleSlot(cancel->hRequest);
                cancel->CloseHandleSlot(cancel->hConnect);
            } else {
                api->closeHandle(hRequest);
                api->closeHandle(hConnect);
            }
            if (nextUrl.empty() || hop == kMaxRedirects) {
                outErr = L"Redirect limit exceeded or missing Location header";
                break;
            }
            currentUrl = std::move(nextUrl);
            continue;
        }

        if (statusCode != 200) {
            wchar_t sb[64]{};
            _snwprintf_s(sb, _TRUNCATE, L"HTTP %lu", static_cast<unsigned long>(statusCode));
            outErr = sb;
            if (cancel) {
                cancel->CloseHandleSlot(cancel->hRequest);
                cancel->CloseHandleSlot(cancel->hConnect);
            } else {
                api->closeHandle(hRequest);
                api->closeHandle(hConnect);
            }
            break;
        }

        std::string body;
        body.reserve(4096);
        bool readOk = true;
        for (;;) {
            if ((cancel && cancel->canceled.load(std::memory_order_acquire)) || gShuttingDown.load(std::memory_order_acquire)) {
                outErr = L"Canceled";
                readOk = false;
                break;
            }
            DWORD avail = 0;
            if (!api->queryDataAvailable(hRequest, &avail)) {
                outErr = FormatWin32Err(GetLastError());
                readOk = false;
                break;
            }
            if (avail == 0) break;
            const size_t chunk = std::min<size_t>(avail, 4096u);
            if (body.size() + chunk > kMaxFeedBytes) {
                outErr = L"Update manifest exceeds 64 KiB limit";
                readOk = false;
                break;
            }
            const size_t prev = body.size();
            body.resize(prev + chunk);
            DWORD actuallyRead = 0;
            if (!api->readData(hRequest, body.data() + prev, static_cast<DWORD>(chunk), &actuallyRead)) {
                outErr = FormatWin32Err(GetLastError());
                readOk = false;
                break;
            }
            body.resize(prev + actuallyRead);
            if (actuallyRead == 0) break;
        }

        if (cancel) {
            cancel->CloseHandleSlot(cancel->hRequest);
            cancel->CloseHandleSlot(cancel->hConnect);
        } else {
            api->closeHandle(hRequest);
            api->closeHandle(hConnect);
        }

        if (readOk) {
            outBody = std::move(body);
            ok = true;
        }
        break;
    }

    if (cancel) {
        cancel->CloseHandleSlot(cancel->hSession);
        cancel->DetachApi();
    } else {
        api->closeHandle(hSession);
    }
    return ok;
}

bool IsChineseUi() noexcept {
    const LANGID lang = CspPlus::CspPlusHost::GetHostLanguage();
    return PRIMARYLANGID(lang) == LANG_CHINESE;
}

int ScalePx(int px, UINT dpi) noexcept {
    return MulDiv(px, static_cast<int>(dpi ? dpi : 96u), 96);
}

UINT QueryWindowDpi(HWND hwnd) noexcept {
    using GetDpiForWindowFn = UINT (WINAPI*)(HWND);
    static auto fn = reinterpret_cast<GetDpiForWindowFn>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
    if (fn && hwnd) {
        const UINT d = fn(hwnd);
        if (d >= 72u && d <= 480u) return d;
    }
    HDC hdc = GetDC(hwnd);
    int dpi = 96;
    if (hdc) {
        dpi = GetDeviceCaps(hdc, LOGPIXELSX);
        ReleaseDC(hwnd, hdc);
    }
    return static_cast<UINT>(dpi > 0 ? dpi : 96);
}

struct UpdateDialogState {
    HWND hwnd = nullptr;
    HWND owner = nullptr;
    HWND statusLabel = nullptr;
    HWND metaLabel = nullptr;
    HWND notesEdit = nullptr;
    HWND openBtn = nullptr;
    HWND closeBtn = nullptr;
    HFONT titleFont = nullptr;
    HFONT bodyFont = nullptr;
    HBRUSH bgBrush = nullptr;
    HBRUSH editBrush = nullptr;
    CspPlus::NativeThemeColors theme{};
    bool zh = true;
    bool finished = false;
    bool doneModal = false;
    std::wstring targetUrl;
    std::shared_ptr<CancelContext> cancelCtx;
    HANDLE workerThread = nullptr;
};

struct WorkerJob {
    HWND dialogHwnd = nullptr;
    std::string currentVersion;
    std::string currentHostSha256;
    std::shared_ptr<CancelContext> cancelCtx;
};

DWORD WINAPI UpdateWorkerProc(LPVOID lpParam) {
    std::unique_ptr<WorkerJob> job(static_cast<WorkerJob*>(lpParam));
    if (!job) return 0;

    auto* result = new CheckResult();
    *result = EvaluateEndpoints(
        DefaultFeedUrls(),
        job->currentVersion,
        job->currentHostSha256,
        &FetchUrlWithWinHttp,
        job->cancelCtx.get(),
        false);

    if (job->cancelCtx && job->cancelCtx->canceled.load(std::memory_order_acquire)) {
        result->status = CheckStatus::Canceled;
    }

    if (job->dialogHwnd && IsWindow(job->dialogHwnd)) {
        if (!PostMessageW(job->dialogHwnd, kWmUpdateCheckComplete, 0, reinterpret_cast<LPARAM>(result))) {
            delete result;
        }
    } else {
        delete result;
    }
    return 0;
}

void ApplyCheckResultToDialog(UpdateDialogState* st, const CheckResult& res) {
    if (!st || !st->hwnd) return;
    st->finished = true;

    const std::wstring curVerW = Utf8ToWide(res.currentVersion);
    const std::wstring latVerW = Utf8ToWide(res.latestVersion);
    const std::wstring pubW = Utf8ToWide(res.publishedAt);

    std::wstring statusText;
    std::wstring metaText;
    std::wstring notesText;
    std::wstring openText;
    bool showOpen = false;
    st->targetUrl.clear();

    if (res.status == CheckStatus::UpdateAvailable) {
        statusText = st->zh
            ? (L"发现新版本：" + latVerW)
            : (L"Update available: " + latVerW);
        metaText = st->zh
            ? (L"当前版本：" + curVerW + L"  ·  发布时间：" + pubW)
            : (L"Current: " + curVerW + L"  ·  Published: " + pubW);
        notesText = st->zh ? res.notesZh : res.notesEn;
        if (notesText.empty()) {
            notesText = st->zh ? res.notesEn : res.notesZh;
        }
        notesText += st->zh
            ? L"\r\n\r\n提示：下载新版本安装器并升级前，请先保存作品并退出主程序。"
            : L"\r\n\r\nTip: Save your work and close the host application before running the updated installer.";
        openText = st->zh ? L"前往发布页下载" : L"Open Release Page";
        st->targetUrl = IsAllowedReleasePageUrl(res.releasePageUrl) ? res.releasePageUrl : CSPPLUS_RELEASES_URL_W;
        showOpen = true;
    } else if (res.status == CheckStatus::UpToDate) {
        statusText = st->zh
            ? (L"当前已是最新版本（" + curVerW + L"）")
            : (L"You are up to date (" + curVerW + L")");
        metaText = st->zh
            ? (L"线上最新版本：" + latVerW + L"  ·  发布时间：" + pubW)
            : (L"Latest release: " + latVerW + L"  ·  Published: " + pubW);
        notesText = st->zh ? res.notesZh : res.notesEn;
        if (notesText.empty()) {
            notesText = st->zh ? L"无需更新。" : L"No update needed.";
        }
        openText = st->zh ? L"查看发布页" : L"View Release Page";
        st->targetUrl = IsAllowedReleasePageUrl(res.releasePageUrl) ? res.releasePageUrl : CSPPLUS_RELEASES_URL_W;
        showOpen = true;
    } else if (res.status == CheckStatus::LocalNewer) {
        statusText = st->zh
            ? (L"当前版本高于线上最新正式版（" + curVerW + L"）")
            : (L"Current build is newer than latest release (" + curVerW + L")");
        metaText = st->zh
            ? (L"线上最新正式版：" + latVerW)
            : (L"Latest public release: " + latVerW);
        notesText = st->zh
            ? L"您正在运行较新的本地或预览构建，无需降级安装。"
            : L"You are running a newer local or preview build.";
        openText = st->zh ? L"打开发布页" : L"Open Releases";
        st->targetUrl = CSPPLUS_RELEASES_URL_W;
        showOpen = true;
    } else {
        statusText = st->zh ? L"无法连接到更新服务器" : L"Unable to check for updates";
        metaText = st->zh
            ? (L"当前版本：" + curVerW)
            : (L"Current version: " + curVerW);
        notesText = st->zh
            ? (L"检查更新未完成（" + res.errorDetail + L"）。\r\n\r\n您仍可点击下方按钮在浏览器中手动打开发布页查看最新版本。")
            : (L"Update check did not complete (" + res.errorDetail + L").\r\n\r\nYou can still open the official Releases page in your browser.");
        openText = st->zh ? L"手动打开发布页" : L"Open Releases Page";
        st->targetUrl = CSPPLUS_RELEASES_URL_W;
        showOpen = true;
    }

    SetWindowTextW(st->statusLabel, statusText.c_str());
    SetWindowTextW(st->metaLabel, metaText.c_str());
    const std::wstring normNotes = NormalizeCrLf(notesText);
    SetWindowTextW(st->notesEdit, normNotes.c_str());
    SetWindowTextW(st->closeBtn, st->zh ? L"关闭" : L"Close");
    if (showOpen) {
        SetWindowTextW(st->openBtn, openText.c_str());
        EnableWindow(st->openBtn, TRUE);
        ShowWindow(st->openBtn, SW_SHOW);
    } else {
        EnableWindow(st->openBtn, FALSE);
        ShowWindow(st->openBtn, SW_HIDE);
    }
    InvalidateRect(st->hwnd, nullptr, TRUE);
}

LRESULT CALLBACK UpdateDialogWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<UpdateDialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_NCCREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORDLG: {
        if (!st) break;
        HDC hdc = reinterpret_cast<HDC>(wParam);
        HWND ctrl = reinterpret_cast<HWND>(lParam);
        if (ctrl == st->notesEdit) {
            SetTextColor(hdc, st->theme.textPrimary);
            SetBkColor(hdc, st->theme.controlBg);
            return reinterpret_cast<LRESULT>(st->editBrush);
        }
        SetTextColor(hdc, (ctrl == st->metaLabel) ? st->theme.textMuted : st->theme.textPrimary);
        SetBkColor(hdc, st->theme.panelBg);
        return reinterpret_cast<LRESULT>(st->bgBrush);
    }
    case WM_CTLCOLOREDIT: {
        if (!st) break;
        HDC hdc = reinterpret_cast<HDC>(wParam);
        SetTextColor(hdc, st->theme.textPrimary);
        SetBkColor(hdc, st->theme.controlBg);
        return reinterpret_cast<LRESULT>(st->editBrush);
    }
    case WM_COMMAND: {
        if (!st) break;
        const int id = LOWORD(wParam);
        if (id == kCtrlCloseBtn || id == IDCANCEL) {
            if (st->cancelCtx) st->cancelCtx->Cancel();
            st->doneModal = true;
            DestroyWindow(hwnd);
            return 0;
        }
        if (id == kCtrlOpenBtn && !st->targetUrl.empty() && IsAllowedReleasePageUrl(st->targetUrl)) {
            ShellExecuteW(hwnd, L"open", st->targetUrl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            st->doneModal = true;
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    }
    case kWmUpdateCheckComplete: {
        std::unique_ptr<CheckResult> res(reinterpret_cast<CheckResult*>(lParam));
        if (st && res && res->status != CheckStatus::Canceled) {
            ApplyCheckResultToDialog(st, *res);
        }
        return 0;
    }
    case WM_CLOSE: {
        if (st) {
            if (st->cancelCtx) st->cancelCtx->Cancel();
            st->doneModal = true;
        }
        DestroyWindow(hwnd);
        return 0;
    }
    case WM_DESTROY: {
        if (st) st->doneModal = true;
        return 0;
    }
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void RegisterDialogClassOnce(HINSTANCE hInst) noexcept {
    WNDCLASSEXW wc{};
    if (GetClassInfoExW(hInst, kDialogClassName, &wc)) return;
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = UpdateDialogWndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kDialogClassName;
    RegisterClassExW(&wc);
}

} // namespace

bool ParseVersionTag(std::string_view text, VersionTag& out) noexcept {
    out = {};
    if (text.size() != 6u) return false;
    if (text[0] < '0' || text[0] > '9' || text[1] < '0' || text[1] > '9') return false;
    if (text[2] != 'w') return false;
    if (text[3] < '0' || text[3] > '9' || text[4] < '0' || text[4] > '9') return false;
    if (text[5] < 'a' || text[5] > 'z') return false;
    const int yy = (text[0] - '0') * 10 + (text[1] - '0');
    const int ww = (text[3] - '0') * 10 + (text[4] - '0');
    if (ww < 1 || ww > 53) return false;
    out.year = yy;
    out.week = ww;
    out.suffix = text[5];
    return true;
}

int CompareVersionTags(const VersionTag& a, const VersionTag& b) noexcept {
    if (a.year != b.year) return (a.year < b.year) ? -1 : 1;
    if (a.week != b.week) return (a.week < b.week) ? -1 : 1;
    if (a.suffix != b.suffix) return (a.suffix < b.suffix) ? -1 : 1;
    return 0;
}

bool IsAllowedFeedUrl(std::wstring_view url, bool allowLoopbackForTests) noexcept {
    ParsedUrl p{};
    if (!ParseSimpleUrl(url, p)) return false;

    if (allowLoopbackForTests && !p.isHttps && p.hostLower == L"127.0.0.1") {
        return !p.hasQueryOrFragment;
    }
    if (!p.isHttps) return false;

    if (p.hostLower == L"github.com") {
        return !p.hasQueryOrFragment && StartsWithCaseInsensitive(p.path, L"/FinderBGG/csp-tool-plus/releases/");
    }
    if (p.hostLower == L"finderbgg.github.io") {
        return !p.hasQueryOrFragment && StartsWithCaseInsensitive(p.path, L"/csp-tool-plus/");
    }
    if (p.hostLower == L"raw.githubusercontent.com") {
        return !p.hasQueryOrFragment && StartsWithCaseInsensitive(p.path, L"/FinderBGG/csp-tool-plus/");
    }
    // GitHub Releases asset redirects land on githubusercontent signed blob URLs (may carry GitHub sig query params).
    if (p.hostLower == L"objects.githubusercontent.com" ||
        p.hostLower == L"release-assets.githubusercontent.com") {
        return p.port == INTERNET_DEFAULT_HTTPS_PORT && p.path.size() > 1u;
    }
    return false;
}

bool IsAllowedReleasePageUrl(std::wstring_view url) noexcept {
    ParsedUrl p{};
    if (!ParseSimpleUrl(url, p)) return false;
    if (!p.isHttps || p.hasQueryOrFragment || p.port != INTERNET_DEFAULT_HTTPS_PORT) return false;
    if (p.hostLower != L"github.com") return false;
    return _wcsicmp(p.path.c_str(), L"/FinderBGG/csp-tool-plus/releases") == 0 ||
           StartsWithCaseInsensitive(p.path, L"/FinderBGG/csp-tool-plus/releases/");
}

bool ParseUpdateManifestJson(std::string_view jsonUtf8, UpdateManifest& out, std::string* errOut) {
    out = {};
    auto fail = [&](const char* msg) -> bool {
        if (errOut) *errOut = msg;
        return false;
    };

    if (jsonUtf8.empty() || jsonUtf8.size() > kMaxFeedBytes) {
        return fail("manifest empty or exceeds 64 KiB");
    }
    if (!CspProfileV2::IsValidUtf8(jsonUtf8)) {
        return fail("invalid UTF-8");
    }

    CspProfileV2::JsonValue root{};
    std::string parseErr;
    const std::string jsonCopy(jsonUtf8);
    CspProfileV2::JsonParser parser{jsonCopy};
    if (!parser.Parse(root, &parseErr) || !root.IsObject()) {
        if (errOut) *errOut = parseErr.empty() ? "root must be JSON object" : parseErr;
        return false;
    }

    const auto* schemaV = root.Field("schemaVersion");
    if (!schemaV || !schemaV->IsInt() || schemaV->intVal != 1) {
        return fail("unsupported schemaVersion");
    }
    const auto* channelV = root.Field("channel");
    if (!channelV || !channelV->IsString() || channelV->strVal != "stable") {
        return fail("unsupported channel");
    }
    const auto* verV = root.Field("version");
    VersionTag parsedVer{};
    if (!verV || !verV->IsString() || !ParseVersionTag(verV->strVal, parsedVer)) {
        return fail("invalid version format");
    }
    out.version = verV->strVal;

    const auto* pubV = root.Field("publishedAt");
    if (!pubV || !pubV->IsString() || pubV->strVal.size() < 10u || pubV->strVal.size() > 40u) {
        return fail("invalid publishedAt");
    }
    out.publishedAt = pubV->strVal;

    const auto* relPageV = root.Field("releasePageUrl");
    if (!relPageV || !relPageV->IsString()) {
        return fail("missing releasePageUrl");
    }
    out.releasePageUrl = Utf8ToWide(relPageV->strVal);
    if (!IsAllowedReleasePageUrl(out.releasePageUrl)) {
        return fail("untrusted releasePageUrl");
    }

    const auto* assetV = root.Field("asset");
    if (!assetV || !assetV->IsObject()) {
        return fail("missing asset object");
    }
    const auto* fnameV = assetV->Field("fileName");
    if (!fnameV || !fnameV->IsString() || fnameV->strVal.size() < 11u || fnameV->strVal.size() > 160u ||
        fnameV->strVal.find('/') != std::string::npos || fnameV->strVal.find('\\') != std::string::npos ||
        fnameV->strVal.find("..") != std::string::npos) {
        return fail("invalid asset.fileName");
    }
    out.assetFileName = fnameV->strVal;

    const auto* sizeV = assetV->Field("size");
    if (!sizeV || !sizeV->IsInt() || sizeV->intVal < 100000 || sizeV->intVal > 200000000) {
        return fail("invalid asset.size");
    }
    out.assetSize = sizeV->intVal;

    const auto* shaV = assetV->Field("sha256");
    if (!shaV || !shaV->IsString() || !IsAsciiLowerHex64(shaV->strVal)) {
        return fail("invalid asset.sha256");
    }
    out.assetSha256 = shaV->strVal;

    const auto* urlsV = assetV->Field("urls");
    if (!urlsV || !urlsV->IsArray() || urlsV->arrVal.empty() || urlsV->arrVal.size() > 4u) {
        return fail("invalid asset.urls");
    }
    for (const auto& item : urlsV->arrVal) {
        if (!item.IsString()) return fail("asset.urls element must be string");
        std::wstring u = Utf8ToWide(item.strVal);
        ParsedUrl pu{};
        if (!ParseSimpleUrl(u, pu) || !pu.isHttps || pu.hasQueryOrFragment) {
            return fail("asset.urls element must be clean HTTPS URL");
        }
        out.assetUrls.push_back(std::move(u));
    }

    const auto* notesV = root.Field("notes");
    if (notesV && notesV->IsObject()) {
        if (const auto* zhV = notesV->Field("zh-CN"); zhV && zhV->IsString() && zhV->strVal.size() <= 4000u) {
            out.notesZh = Utf8ToWide(zhV->strVal);
        }
        if (const auto* enV = notesV->Field("en-US"); enV && enV->IsString() && enV->strVal.size() <= 4000u) {
            out.notesEn = Utf8ToWide(enV->strVal);
        }
    }

    if (const auto* hostsV = root.Field("supportedHostSha256"); hostsV && hostsV->IsArray()) {
        if (hostsV->arrVal.size() > 256u) return fail("supportedHostSha256 too large");
        for (const auto& h : hostsV->arrVal) {
            if (!h.IsString() || !IsAsciiLowerHex64(h.strVal)) {
                return fail("invalid supportedHostSha256 entry");
            }
            out.supportedHostSha256.push_back(h.strVal);
        }
    }

    return true;
}

std::vector<std::wstring> DefaultFeedUrls() {
    return {
        CSPPLUS_UPDATE_FEED_PRIMARY_W,
        CSPPLUS_UPDATE_FEED_FALLBACK_W,
    };
}

CheckResult EvaluateEndpoints(
    const std::vector<std::wstring>& feedUrls,
    std::string_view currentVersion,
    std::string_view currentHostSha256,
    FetchFn fetcher,
    void* userCtx,
    bool allowLoopbackForTests) {
    CheckResult res{};
    res.currentVersion = std::string(currentVersion);
    res.releasePageUrl = CSPPLUS_RELEASES_URL_W;

    VersionTag curTag{};
    if (!ParseVersionTag(currentVersion, curTag)) {
        res.status = CheckStatus::Failed;
        res.errorDetail = L"Invalid local version tag";
        return res;
    }
    if (!fetcher || feedUrls.empty()) {
        res.status = CheckStatus::Failed;
        res.errorDetail = L"No update endpoints configured";
        return res;
    }

    const std::string hostLower = ToLowerAscii(currentHostSha256);
    res.currentHostKnown = IsAsciiLowerHex64(hostLower);

    std::wstring lastErr = L"Network unreachable";
    for (const auto& url : feedUrls) {
        if (!IsAllowedFeedUrl(url, allowLoopbackForTests)) {
            lastErr = L"Blocked untrusted update feed URL";
            continue;
        }
        std::string body;
        std::wstring fetchErr;
        if (!fetcher(url, body, fetchErr, userCtx)) {
            if (!fetchErr.empty()) lastErr = fetchErr;
            if (lastErr == L"Canceled") {
                res.status = CheckStatus::Canceled;
                res.errorDetail = lastErr;
                return res;
            }
            continue;
        }

        UpdateManifest mf{};
        std::string parseErr;
        if (!ParseUpdateManifestJson(body, mf, &parseErr)) {
            lastErr = L"Invalid manifest: " + Utf8ToWide(parseErr);
            continue;
        }

        VersionTag remoteTag{};
        if (!ParseVersionTag(mf.version, remoteTag)) {
            lastErr = L"Invalid remote version";
            continue;
        }

        res.latestVersion = mf.version;
        res.publishedAt = mf.publishedAt;
        res.releasePageUrl = mf.releasePageUrl;
        res.notesZh = mf.notesZh;
        res.notesEn = mf.notesEn;
        res.sourceFeedUrl = url;

        if (res.currentHostKnown) {
            res.currentHostSupportedInLatest =
                std::find(mf.supportedHostSha256.begin(), mf.supportedHostSha256.end(), hostLower) !=
                mf.supportedHostSha256.end();
        }

        const int cmp = CompareVersionTags(remoteTag, curTag);
        if (cmp > 0) {
            res.status = CheckStatus::UpdateAvailable;
        } else if (cmp == 0) {
            res.status = CheckStatus::UpToDate;
        } else {
            res.status = CheckStatus::LocalNewer;
        }
        return res;
    }

    res.status = CheckStatus::Failed;
    res.errorDetail = lastErr;
    return res;
}

bool IsDialogOpen() noexcept {
    return gDialogOpen.load(std::memory_order_acquire);
}

void Shutdown() noexcept {
    gShuttingDown.store(true, std::memory_order_release);
}

void ShowUpdateDialog(HWND owner) noexcept {
    if (gShuttingDown.load(std::memory_order_acquire)) return;
    bool expected = false;
    if (!gDialogOpen.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return;
    }

    try {
        if (!owner || !IsWindow(owner)) {
            owner = CspPlus::CspPlusHost::GetNativeWindowHandle();
        }
        HINSTANCE hInst = CspPlus::CspPlusHooks::GetCoreModule();
        if (!hInst) hInst = GetModuleHandleW(nullptr);
        RegisterDialogClassOnce(hInst);

        UpdateDialogState st{};
        st.owner = owner;
        st.zh = IsChineseUi();
        st.theme = CspPlus::CspPlusHost::GetNativeThemeColors();
        st.bgBrush = CreateSolidBrush(st.theme.panelBg);
        st.editBrush = CreateSolidBrush(st.theme.controlBg);
        st.cancelCtx = std::make_shared<CancelContext>();

        const UINT dpi = QueryWindowDpi(owner);
        const int winW = ScalePx(470, dpi);
        const int winH = ScalePx(286, dpi);

        RECT ownerRc{};
        int posX = CW_USEDEFAULT;
        int posY = CW_USEDEFAULT;
        if (owner && GetWindowRect(owner, &ownerRc)) {
            posX = ownerRc.left + ((ownerRc.right - ownerRc.left) - winW) / 2;
            posY = ownerRc.top + ((ownerRc.bottom - ownerRc.top) - winH) / 2;
        }

        const wchar_t* caption = st.zh ? L"清漆层 · 检查更新" : L"CSP Tool PLUS · Check for Updates";
        st.hwnd = CreateWindowExW(
            WS_EX_DLGMODALFRAME,
            kDialogClassName,
            caption,
            WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN,
            posX, posY, winW, winH,
            owner,
            nullptr,
            hInst,
            &st);

        if (st.hwnd) {
            const BOOL dark = st.theme.isDark ? TRUE : FALSE;
            DwmSetWindowAttribute(st.hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));

            st.titleFont = CreateFontW(
                -ScalePx(16, dpi), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
            st.bodyFont = CreateFontW(
                -ScalePx(13, dpi), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");

            RECT cr{};
            GetClientRect(st.hwnd, &cr);
            const int cw = cr.right - cr.left;
            const int ch = cr.bottom - cr.top;
            const int pad = ScalePx(16, dpi);
            const int innerW = cw - pad * 2;

            const int statusY = pad;
            const int statusH = ScalePx(24, dpi);
            const int metaY = statusY + statusH + ScalePx(4, dpi);
            const int metaH = ScalePx(18, dpi);
            const int btnH = ScalePx(30, dpi);
            const int btnY = ch - pad - btnH;
            const int notesY = metaY + metaH + ScalePx(10, dpi);
            const int notesH = std::max(ScalePx(60, dpi), btnY - notesY - ScalePx(12, dpi));

            const std::wstring initStatus = st.zh ? L"正在检查更新…" : L"Checking for updates…";
            const std::wstring initMeta = st.zh
                ? (L"当前版本：" CSPPLUS_PRODUCT_VERSION_W)
                : (L"Current version: " CSPPLUS_PRODUCT_VERSION_W);
            const std::wstring initNotes = st.zh
                ? L"正在通过 HTTPS 获取最新发布清单（仅手动触发、不上传任何设备或作品信息）…"
                : L"Fetching latest release manifest over HTTPS (manual check only; zero telemetry)…";

            st.statusLabel = CreateWindowExW(
                0, L"STATIC", initStatus.c_str(),
                WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
                pad, statusY, innerW, statusH,
                st.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCtrlStatus)), hInst, nullptr);
            st.metaLabel = CreateWindowExW(
                0, L"STATIC", initMeta.c_str(),
                WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
                pad, metaY, innerW, metaH,
                st.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCtrlMeta)), hInst, nullptr);
            st.notesEdit = CreateWindowExW(
                WS_EX_CLIENTEDGE, L"EDIT", initNotes.c_str(),
                WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_LEFT | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                pad, notesY, innerW, notesH,
                st.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCtrlNotes)), hInst, nullptr);

            const int openW = ScalePx(150, dpi);
            const int closeW = ScalePx(96, dpi);
            st.openBtn = CreateWindowExW(
                0, L"BUTTON", st.zh ? L"前往发布页下载" : L"Open Release Page",
                WS_CHILD | WS_TABSTOP | BS_DEFPUSHBUTTON,
                pad, btnY, openW, btnH,
                st.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCtrlOpenBtn)), hInst, nullptr);
            EnableWindow(st.openBtn, FALSE);

            st.closeBtn = CreateWindowExW(
                0, L"BUTTON", st.zh ? L"取消" : L"Cancel",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                cw - pad - closeW, btnY, closeW, btnH,
                st.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCtrlCloseBtn)), hInst, nullptr);

            SendMessageW(st.statusLabel, WM_SETFONT, reinterpret_cast<WPARAM>(st.titleFont), TRUE);
            SendMessageW(st.metaLabel, WM_SETFONT, reinterpret_cast<WPARAM>(st.bodyFont), TRUE);
            SendMessageW(st.notesEdit, WM_SETFONT, reinterpret_cast<WPARAM>(st.bodyFont), TRUE);
            SendMessageW(st.openBtn, WM_SETFONT, reinterpret_cast<WPARAM>(st.bodyFont), TRUE);
            SendMessageW(st.closeBtn, WM_SETFONT, reinterpret_cast<WPARAM>(st.bodyFont), TRUE);

            const wchar_t* themeName = st.theme.isDark ? L"DarkMode_Explorer" : L"Explorer";
            SetWindowTheme(st.notesEdit, themeName, nullptr);
            SetWindowTheme(st.openBtn, themeName, nullptr);
            SetWindowTheme(st.closeBtn, themeName, nullptr);

            // Launch worker thread
            auto* job = new WorkerJob();
            job->dialogHwnd = st.hwnd;
            job->currentVersion = CSPPLUS_PRODUCT_VERSION_A;
            if (const auto* prof = CspPlus::CspPlusAddresses::Profile()) {
                job->currentHostSha256 = prof->host.sha256;
            }
            job->cancelCtx = st.cancelCtx;
            st.workerThread = CreateThread(nullptr, 0, &UpdateWorkerProc, job, 0, nullptr);
            if (!st.workerThread) {
                delete job;
                CheckResult errRes{};
                errRes.status = CheckStatus::Failed;
                errRes.currentVersion = CSPPLUS_PRODUCT_VERSION_A;
                errRes.errorDetail = L"Failed to start worker thread";
                ApplyCheckResultToDialog(&st, errRes);
            }

            const bool ownerWasEnabled = (owner && IsWindow(owner) && IsWindowEnabled(owner) != FALSE);
            if (ownerWasEnabled) EnableWindow(owner, FALSE);

            ShowWindow(st.hwnd, SW_SHOWNORMAL);
            UpdateWindow(st.hwnd);

            MSG msg{};
            BOOL gm = 0;
            while (!st.doneModal && (gm = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
                if (!IsDialogMessageW(st.hwnd, &msg)) {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
            }
            if (gm == 0) {
                PostQuitMessage(static_cast<int>(msg.wParam));
            }

            if (ownerWasEnabled && IsWindow(owner)) {
                EnableWindow(owner, TRUE);
                SetForegroundWindow(owner);
            }

            if (st.cancelCtx) st.cancelCtx->Cancel();
            if (st.workerThread) {
                WaitForSingleObject(st.workerThread, 3000);
                CloseHandle(st.workerThread);
                st.workerThread = nullptr;
            }
            if (st.titleFont) DeleteObject(st.titleFont);
            if (st.bodyFont) DeleteObject(st.bodyFont);
        }

        if (st.bgBrush) DeleteObject(st.bgBrush);
        if (st.editBrush) DeleteObject(st.editBrush);
    } catch (...) {
        CspPlus::CspPlusHost::Log("UpdateChecker", "Unexpected exception in ShowUpdateDialog.");
    }

    gDialogOpen.store(false, std::memory_order_release);
}

} // namespace UpdateChecker
