/*
 * UpdateChecker.cpp — Manual Update Check (Dynamic WinHTTP) & Launcher-Style Rounded Dialog
 */

#include "UpdateChecker.h"

#include "BrandIcon64.h"
#include "CspPlusCoreApi.h"
#include "CspPlusVersion.h"
#include "HostProfileV2Loader.h"
#include "UiLanguage.h"

#include <d2d1.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <uxtheme.h>
#include <windowsx.h>
#include <winhttp.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <memory>
#include <string>
#include <vector>

#pragma comment(lib, "d2d1.lib")

namespace UpdateChecker {
namespace {

constexpr UINT kWmUpdateCheckComplete = WM_APP + 0x41u;
constexpr UINT_PTR kAnimTimerId = 0x55A1u;
constexpr UINT kAnimTimerMs = 30u;
constexpr int kCtrlNotes = 1003;
constexpr wchar_t kDialogClassName[] = L"CSPToolPLUS.UpdateCheckDialog.2";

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
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWCP_ROUND
#define DWMWCP_ROUND 2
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
    return !CspPlus::UiLanguage::IsEnglish();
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

D2D1_COLOR_F ToD2DColor(COLORREF c, float a = 1.0f) noexcept {
    return D2D1::ColorF(
        static_cast<float>(GetRValue(c)) / 255.0f,
        static_cast<float>(GetGValue(c)) / 255.0f,
        static_cast<float>(GetBValue(c)) / 255.0f,
        a);
}

D2D1_RECT_F ToD2DRect(const RECT& r) noexcept {
    return D2D1::RectF(
        static_cast<float>(r.left),
        static_cast<float>(r.top),
        static_cast<float>(r.right),
        static_cast<float>(r.bottom));
}

enum class HitButton : int {
    None = 0,
    CloseX = 1,
    Retry = 2,
    Open = 3,
    CloseAction = 4,
};

enum class BadgeKind : int {
    Checking = 0,
    UpdateAvailable = 1,
    UpToDate = 2,
    LocalNewer = 3,
    Failed = 4,
};

struct UpdateDialogState {
    HWND hwnd = nullptr;
    HWND owner = nullptr;
    HWND notesEdit = nullptr;
    HFONT headerFont = nullptr;
    HFONT headlineFont = nullptr;
    HFONT bodyFont = nullptr;
    HFONT smallFont = nullptr;
    HFONT badgeFont = nullptr;
    HFONT buttonFont = nullptr;
    HBRUSH notesBrush = nullptr;
    ID2D1Factory* d2dFactory = nullptr;
    ID2D1DCRenderTarget* d2dRt = nullptr;

    LauncherPalette pal{};
    DialogLayout layout{};
    UINT dpi = 96u;
    bool zh = true;
    bool checking = true;
    bool showOpenBtn = false;
    bool showRetryBtn = false;
    bool doneModal = false;
    bool mouseTracked = false;
    uint64_t checkSerial = 0;
    float animPhase = 0.0f;

    BadgeKind badgeKind = BadgeKind::Checking;
    HitButton hoverBtn = HitButton::None;
    HitButton pressedBtn = HitButton::None;

    std::wstring windowTitle;
    std::wstring badgeText;
    std::wstring headlineText;
    std::wstring metaText;
    std::wstring notesHeaderText;
    std::wstring openBtnText;
    std::wstring retryBtnText;
    std::wstring closeBtnText;
    std::wstring targetUrl;

    std::shared_ptr<CancelContext> cancelCtx;
    HANDLE workerThread = nullptr;
};

struct WorkerJob {
    HWND dialogHwnd = nullptr;
    uint64_t serial = 0;
    std::string currentVersion;
    std::string currentHostSha256;
    std::shared_ptr<CancelContext> cancelCtx;
};

void ReleaseD2DResources(UpdateDialogState* st) noexcept {
    if (!st) return;
    if (st->d2dRt) {
        st->d2dRt->Release();
        st->d2dRt = nullptr;
    }
    if (st->d2dFactory) {
        st->d2dFactory->Release();
        st->d2dFactory = nullptr;
    }
}

void EnsureD2DResources(UpdateDialogState* st) noexcept {
    if (!st || st->d2dRt) return;
    if (!st->d2dFactory) {
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &st->d2dFactory))) {
            st->d2dFactory = nullptr;
            return;
        }
    }
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
        96.0f, 96.0f,
        D2D1_RENDER_TARGET_USAGE_NONE,
        D2D1_FEATURE_LEVEL_DEFAULT);
    if (FAILED(st->d2dFactory->CreateDCRenderTarget(&props, &st->d2dRt))) {
        st->d2dRt = nullptr;
    }
}

void DestroyDialogFonts(UpdateDialogState* st) noexcept {
    if (!st) return;
    auto del = [](HFONT& f) {
        if (f) {
            DeleteObject(f);
            f = nullptr;
        }
    };
    del(st->headerFont);
    del(st->headlineFont);
    del(st->bodyFont);
    del(st->smallFont);
    del(st->badgeFont);
    del(st->buttonFont);
}

void RebuildDialogFonts(UpdateDialogState* st, UINT dpi) noexcept {
    if (!st) return;
    DestroyDialogFonts(st);
    const wchar_t* face = st->zh ? L"Microsoft YaHei UI" : L"Segoe UI";
    auto mk = [&](int px96, int weight) -> HFONT {
        return CreateFontW(
            -ScalePx(px96, dpi), 0, 0, 0, weight, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, face);
    };
    st->headerFont = mk(14, FW_SEMIBOLD);
    st->headlineFont = mk(17, FW_SEMIBOLD);
    st->bodyFont = mk(13, FW_NORMAL);
    st->smallFont = mk(12, FW_NORMAL);
    st->badgeFont = mk(11, FW_SEMIBOLD);
    st->buttonFont = mk(13, FW_SEMIBOLD);
    if (st->notesEdit && IsWindow(st->notesEdit)) {
        SendMessageW(st->notesEdit, WM_SETFONT, reinterpret_cast<WPARAM>(st->bodyFont), TRUE);
    }
}

void ApplyRoundedWindowRegion(HWND hwnd, const DialogLayout& lay) noexcept {
    if (!hwnd || lay.winW <= 0 || lay.winH <= 0) return;
    const int d = lay.cornerRadius * 2;
    HRGN rgn = CreateRoundRectRgn(0, 0, lay.winW + 1, lay.winH + 1, d, d);
    if (rgn) {
        if (!SetWindowRgn(hwnd, rgn, TRUE)) {
            DeleteObject(rgn);
        }
    }
}

void SyncChildControlsLayout(UpdateDialogState* st) noexcept {
    if (!st || !st->hwnd) return;
    st->layout = ComputeDialogLayout(st->dpi, st->showOpenBtn, st->showRetryBtn, st->checking);
    if (st->notesEdit && IsWindow(st->notesEdit)) {
        const RECT& nr = st->layout.notesEditRc;
        SetWindowPos(
            st->notesEdit, nullptr,
            nr.left, nr.top,
            (std::max)(1, static_cast<int>(nr.right - nr.left)),
            (std::max)(1, static_cast<int>(nr.bottom - nr.top)),
            SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

HitButton HitTestLauncherButton(const UpdateDialogState* st, POINT pt) noexcept {
    if (!st) return HitButton::None;
    if (PtInRect(&st->layout.closeBtnRc, pt)) return HitButton::CloseX;
    if (st->showRetryBtn && PtInRect(&st->layout.retryBtnRc, pt)) return HitButton::Retry;
    if (st->showOpenBtn && PtInRect(&st->layout.openBtnRc, pt)) return HitButton::Open;
    if (PtInRect(&st->layout.closeActionBtnRc, pt)) return HitButton::CloseAction;
    return HitButton::None;
}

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
        if (!PostMessageW(job->dialogHwnd, kWmUpdateCheckComplete, static_cast<WPARAM>(job->serial), reinterpret_cast<LPARAM>(result))) {
            delete result;
        }
    } else {
        delete result;
    }
    return 0;
}

void JoinPreviousWorker(UpdateDialogState* st) noexcept {
    if (!st) return;
    if (st->cancelCtx) st->cancelCtx->Cancel();
    if (st->workerThread) {
        WaitForSingleObject(st->workerThread, 3000);
        CloseHandle(st->workerThread);
        st->workerThread = nullptr;
    }
}

void ApplyCheckResultToDialog(UpdateDialogState* st, const CheckResult& res);

void StartUpdateCheckWorker(UpdateDialogState* st) {
    if (!st || !st->hwnd) return;
    JoinPreviousWorker(st);

    ++st->checkSerial;
    st->checking = true;
    st->showOpenBtn = false;
    st->showRetryBtn = false;
    st->badgeKind = BadgeKind::Checking;
    st->animPhase = 0.0f;
    st->targetUrl.clear();

    st->windowTitle = st->zh ? L"CSP Tool PLUS · 检查更新" : L"CSP Tool PLUS · Check for Updates";
    st->badgeText = st->zh ? L"正在检查" : L"Checking";
    st->headlineText = st->zh ? L"正在连接更新源…" : L"Checking for updates…";
    st->metaText = st->zh
        ? (L"当前版本：" CSPPLUS_PRODUCT_VERSION_W)
        : (L"Current version: " CSPPLUS_PRODUCT_VERSION_W);
    st->notesHeaderText = st->zh ? L"检查状态" : L"Status";
    st->retryBtnText = st->zh ? L"重新检查" : L"Check Again";
    st->closeBtnText = st->zh ? L"取消" : L"Cancel";

    const std::wstring initNotes = st->zh
        ? L"正在通过 HTTPS 获取最新发布清单（仅手动触发、不上传任何设备或作品信息）…"
        : L"Fetching latest release manifest over HTTPS (manual check only; zero telemetry)…";
    if (st->notesEdit && IsWindow(st->notesEdit)) {
        SetWindowTextW(st->notesEdit, initNotes.c_str());
    }
    SyncChildControlsLayout(st);
    SetTimer(st->hwnd, kAnimTimerId, kAnimTimerMs, nullptr);
    InvalidateRect(st->hwnd, nullptr, FALSE);

    st->cancelCtx = std::make_shared<CancelContext>();
    auto* job = new WorkerJob();
    job->dialogHwnd = st->hwnd;
    job->serial = st->checkSerial;
    job->currentVersion = CSPPLUS_PRODUCT_VERSION_A;
    if (const auto* prof = CspPlus::CspPlusAddresses::Profile()) {
        job->currentHostSha256 = prof->host.sha256;
    }
    job->cancelCtx = st->cancelCtx;

    st->workerThread = CreateThread(nullptr, 0, &UpdateWorkerProc, job, 0, nullptr);
    if (!st->workerThread) {
        delete job;
        CheckResult errRes{};
        errRes.status = CheckStatus::Failed;
        errRes.currentVersion = CSPPLUS_PRODUCT_VERSION_A;
        errRes.errorDetail = L"Failed to start worker thread";
        ApplyCheckResultToDialog(st, errRes);
    }
}

void ApplyCheckResultToDialog(UpdateDialogState* st, const CheckResult& res) {
    if (!st || !st->hwnd) return;
    st->checking = false;
    KillTimer(st->hwnd, kAnimTimerId);

    const std::wstring curVerW = Utf8ToWide(res.currentVersion);
    const std::wstring latVerW = Utf8ToWide(res.latestVersion);
    std::wstring pubShort = Utf8ToWide(res.publishedAt);
    if (pubShort.size() > 10u) pubShort.resize(10u);

    std::wstring hostSupportNote;
    if (res.currentHostKnown && (res.status == CheckStatus::UpdateAvailable || res.status == CheckStatus::UpToDate)) {
        hostSupportNote = res.currentHostSupportedInLatest
            ? (st->zh ? L" · 当前宿主已支持" : L" · Host supported")
            : (st->zh ? L" · 当前宿主暂未列入" : L" · Host not listed");
    }

    std::wstring notesText;
    st->targetUrl.clear();
    st->showOpenBtn = true;
    st->showRetryBtn = true;
    st->retryBtnText = st->zh ? L"重新检查" : L"Check Again";
    st->closeBtnText = st->zh ? L"关闭" : L"Close";

    if (res.status == CheckStatus::UpdateAvailable) {
        st->badgeKind = BadgeKind::UpdateAvailable;
        st->badgeText = st->zh ? L"发现新版本" : L"Update Ready";
        st->headlineText = st->zh
            ? (L"新版本 " + latVerW + L" 可供下载")
            : (L"Version " + latVerW + L" is available");
        st->metaText = st->zh
            ? (L"当前 " + curVerW + L" → 最新 " + latVerW + (pubShort.empty() ? L"" : L" · " + pubShort) + hostSupportNote)
            : (L"Current " + curVerW + L" → Latest " + latVerW + (pubShort.empty() ? L"" : L" · " + pubShort) + hostSupportNote);
        st->notesHeaderText = st->zh ? L"更新说明" : L"Release Notes";
        notesText = st->zh ? res.notesZh : res.notesEn;
        if (notesText.empty()) notesText = st->zh ? res.notesEn : res.notesZh;
        notesText += st->zh
            ? L"\r\n\r\n提示：下载新版本安装器并升级前，请先保存作品并退出主程序。"
            : L"\r\n\r\nTip: Save your work and close the host application before running the updated installer.";
        st->openBtnText = st->zh ? L"前往发布页下载" : L"Open Release Page";
        st->targetUrl = IsAllowedReleasePageUrl(res.releasePageUrl) ? res.releasePageUrl : CSPPLUS_RELEASES_URL_W;
    } else if (res.status == CheckStatus::UpToDate) {
        st->badgeKind = BadgeKind::UpToDate;
        st->badgeText = st->zh ? L"已是最新" : L"Up to Date";
        st->headlineText = st->zh
            ? (L"当前已是最新版本（" + curVerW + L"）")
            : (L"You are up to date (" + curVerW + L")");
        st->metaText = st->zh
            ? (L"最新正式版 " + latVerW + (pubShort.empty() ? L"" : L" · 发布于 " + pubShort) + hostSupportNote)
            : (L"Latest release " + latVerW + (pubShort.empty() ? L"" : L" · Published " + pubShort) + hostSupportNote);
        st->notesHeaderText = st->zh ? L"版本说明" : L"Release Notes";
        notesText = st->zh ? res.notesZh : res.notesEn;
        if (notesText.empty()) notesText = st->zh ? res.notesEn : res.notesZh;
        if (notesText.empty()) notesText = st->zh ? L"当前版本与线上最新发布一致，无需更新。" : L"Your installation matches the latest public release.";
        st->openBtnText = st->zh ? L"查看发布页" : L"View Release Page";
        st->targetUrl = IsAllowedReleasePageUrl(res.releasePageUrl) ? res.releasePageUrl : CSPPLUS_RELEASES_URL_W;
    } else if (res.status == CheckStatus::LocalNewer) {
        st->badgeKind = BadgeKind::LocalNewer;
        st->badgeText = st->zh ? L"预览构建" : L"Preview Build";
        st->headlineText = st->zh
            ? (L"本地版本高于最新正式版（" + curVerW + L"）")
            : (L"Local build is newer (" + curVerW + L")");
        st->metaText = st->zh
            ? (L"线上最新正式版：" + latVerW)
            : (L"Latest public release: " + latVerW);
        st->notesHeaderText = st->zh ? L"状态说明" : L"Details";
        notesText = st->zh
            ? L"您正在运行较新的本地或开发预览构建，无需降级安装。"
            : L"You are running a newer local or preview build. No downgrade is needed.";
        st->openBtnText = st->zh ? L"打开发布页" : L"Open Releases";
        st->targetUrl = CSPPLUS_RELEASES_URL_W;
    } else {
        st->badgeKind = BadgeKind::Failed;
        st->badgeText = st->zh ? L"检查失败" : L"Check Failed";
        st->headlineText = st->zh ? L"无法连接到更新服务器" : L"Unable to reach update server";
        st->metaText = st->zh
            ? (L"当前版本：" + curVerW)
            : (L"Current version: " + curVerW);
        st->notesHeaderText = st->zh ? L"故障信息" : L"Error Details";
        notesText = st->zh
            ? (L"检查更新未完成（" + res.errorDetail + L"）。\r\n\r\n您可点击左下角“重新检查”，或点击右下角按钮在浏览器中打开发布页。")
            : (L"Update check did not complete (" + res.errorDetail + L").\r\n\r\nClick \"Check Again\" to retry, or open the official Releases page in your browser.");
        st->openBtnText = st->zh ? L"手动打开发布页" : L"Open Releases Page";
        st->targetUrl = CSPPLUS_RELEASES_URL_W;
    }

    if (st->notesEdit && IsWindow(st->notesEdit)) {
        const std::wstring normNotes = NormalizeCrLf(notesText);
        SetWindowTextW(st->notesEdit, normNotes.c_str());
    }
    SyncChildControlsLayout(st);
    InvalidateRect(st->hwnd, nullptr, FALSE);
}

// Draw the brand squircle icon matching assets/branding/csp-tool-plus-icon.png (fallback to vector badge).
void DrawProgrammaticCPlusBadgeD2D(ID2D1DCRenderTarget* rt, ID2D1Factory* factory, const RECT& rc) noexcept {
    if (!rt || !factory) return;
    const float x = static_cast<float>(rc.left);
    const float y = static_cast<float>(rc.top);
    const float side = static_cast<float>((std::min)(rc.right - rc.left, rc.bottom - rc.top));
    if (side < 8.0f) return;

    ID2D1Bitmap* brandBmp = nullptr;
    const D2D1_BITMAP_PROPERTIES bmpProps = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (SUCCEEDED(rt->CreateBitmap(
            D2D1::SizeU(CspPlusBrandIcon::kWidth, CspPlusBrandIcon::kHeight),
            CspPlusBrandIcon::kBgra64,
            CspPlusBrandIcon::kWidth * 4u,
            &bmpProps,
            &brandBmp)) && brandBmp) {
        rt->DrawBitmap(
            brandBmp,
            D2D1::RectF(x, y, x + side, y + side),
            1.0f,
            D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        brandBmp->Release();
        return;
    }

    const float rad = side * 0.24f;
    const D2D1_ROUNDED_RECT sq = D2D1::RoundedRect(D2D1::RectF(x, y, x + side, y + side), rad, rad);

    // Subtle dark gradient squircle (#2E343E -> #1C2027)
    D2D1_GRADIENT_STOP stops[2] = {
        { 0.0f, D2D1::ColorF(46.0f / 255.0f, 52.0f / 255.0f, 62.0f / 255.0f, 1.0f) },
        { 1.0f, D2D1::ColorF(28.0f / 255.0f, 32.0f / 255.0f, 39.0f / 255.0f, 1.0f) },
    };
    ID2D1GradientStopCollection* stopCol = nullptr;
    ID2D1LinearGradientBrush* bgGrad = nullptr;
    if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, &stopCol))) {
        rt->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(x, y), D2D1::Point2F(x + side, y + side)),
            stopCol,
            &bgGrad);
        stopCol->Release();
    }
    if (bgGrad) {
        rt->FillRoundedRectangle(sq, bgGrad);
        bgGrad->Release();
    }

    ID2D1SolidColorBrush* borderBr = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(D2D1::ColorF(145.0f / 255.0f, 220.0f / 255.0f, 1.0f, 0.35f), &borderBr))) {
        rt->DrawRoundedRectangle(sq, borderBr, (std::max)(1.0f, side * 0.04f));
        borderBr->Release();
    }

    ID2D1StrokeStyle* roundCap = nullptr;
    D2D1_STROKE_STYLE_PROPERTIES capProps = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
    factory->CreateStrokeStyle(capProps, nullptr, 0, &roundCap);

    // Blue open C arc (42 deg .. 318 deg, clockwise from +X)
    const float cCx = x + side * 0.44f;
    const float cCy = y + side * 0.50f;
    const float cR = side * 0.25f;
    constexpr float kDegToRad = 3.14159265f / 180.0f;
    const D2D1_POINT_2F startPt = D2D1::Point2F(
        cCx + cR * std::cos(42.0f * kDegToRad),
        cCy + cR * std::sin(42.0f * kDegToRad));
    const D2D1_POINT_2F endPt = D2D1::Point2F(
        cCx + cR * std::cos(318.0f * kDegToRad),
        cCy + cR * std::sin(318.0f * kDegToRad));

    ID2D1PathGeometry* arcGeo = nullptr;
    if (SUCCEEDED(factory->CreatePathGeometry(&arcGeo))) {
        ID2D1GeometrySink* sink = nullptr;
        if (SUCCEEDED(arcGeo->Open(&sink))) {
            sink->BeginFigure(startPt, D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddArc(D2D1::ArcSegment(
                endPt, D2D1::SizeF(cR, cR), 0.0f,
                D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_LARGE));
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            sink->Close();
            sink->Release();
        }
        ID2D1SolidColorBrush* blueBr = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(D2D1::ColorF(46.0f / 255.0f, 154.0f / 255.0f, 1.0f, 1.0f), &blueBr))) {
            rt->DrawGeometry(arcGeo, blueBr, (std::max)(2.0f, side * 0.125f), roundCap);
            blueBr->Release();
        }
        arcGeo->Release();
    }

    // Crisp white '+' on right
    const float pCx = x + side * 0.66f;
    const float pCy = y + side * 0.50f;
    const float arm = side * 0.13f;
    const float pW = (std::max)(1.6f, side * 0.095f);
    ID2D1SolidColorBrush* whiteBr = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &whiteBr))) {
        rt->DrawLine(D2D1::Point2F(pCx - arm, pCy), D2D1::Point2F(pCx + arm, pCy), whiteBr, pW, roundCap);
        rt->DrawLine(D2D1::Point2F(pCx, pCy - arm), D2D1::Point2F(pCx, pCy + arm), whiteBr, pW, roundCap);
        whiteBr->Release();
    }

    if (roundCap) roundCap->Release();
}

void PaintLauncherDialog(HWND hwnd, HDC hdc, UpdateDialogState* st) {
    if (!hwnd || !hdc || !st) return;
    RECT clientRc{};
    GetClientRect(hwnd, &clientRc);
    const int w = clientRc.right - clientRc.left;
    const int h = clientRc.bottom - clientRc.top;
    if (w <= 0 || h <= 0) return;

    HDC memDC = CreateCompatibleDC(hdc);
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = memDC ? CreateDIBSection(memDC, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    HDC target = (memDC && bmp) ? memDC : hdc;
    HGDIOBJ oldBmp = (memDC && bmp) ? SelectObject(memDC, bmp) : nullptr;

    const LauncherPalette& pal = st->pal;
    const DialogLayout& lay = st->layout;

    // Resolve status badge colors
    COLORREF badgeFg = pal.accent;
    COLORREF badgeBg = pal.infoBg;
    switch (st->badgeKind) {
    case BadgeKind::UpdateAvailable: badgeFg = pal.accent;  badgeBg = pal.infoBg;    break;
    case BadgeKind::UpToDate:        badgeFg = pal.success; badgeBg = pal.successBg; break;
    case BadgeKind::LocalNewer:      badgeFg = pal.warn;    badgeBg = pal.warnBg;    break;
    case BadgeKind::Failed:          badgeFg = pal.danger;  badgeBg = pal.dangerBg;  break;
    case BadgeKind::Checking:
    default:                         badgeFg = pal.accent;  badgeBg = pal.infoBg;    break;
    }

    auto resolveBtnFill = [&](HitButton btn, COLORREF norm, COLORREF hov, COLORREF press) -> COLORREF {
        if (st->pressedBtn == btn) return press;
        if (st->hoverBtn == btn) return hov;
        return norm;
    };

    // 1. Paint smooth anti-aliased launcher surfaces & vector icons via Direct2D (with GDI fallback)
    EnsureD2DResources(st);
    bool drewD2D = false;
    if (st->d2dRt && SUCCEEDED(st->d2dRt->BindDC(target, &clientRc))) {
        auto* rt = st->d2dRt;
        rt->BeginDraw();
        rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

        auto fillRR = [&](const RECT& r, float rad, COLORREF fill, COLORREF stroke, float strokeW) {
            ID2D1SolidColorBrush* br = nullptr;
            const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
                D2D1::RectF(r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f), rad, rad);
            if (SUCCEEDED(rt->CreateSolidColorBrush(ToD2DColor(fill), &br))) {
                rt->FillRoundedRectangle(rr, br);
                br->Release();
            }
            if (strokeW > 0.0f && SUCCEEDED(rt->CreateSolidColorBrush(ToD2DColor(stroke), &br))) {
                rt->DrawRoundedRectangle(rr, br, strokeW);
                br->Release();
            }
        };

        // Window background
        rt->Clear(ToD2DColor(pal.windowBg));

        // Top caption surface & subtle bottom divider
        ID2D1SolidColorBrush* capBr = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(ToD2DColor(pal.captionBg), &capBr))) {
            rt->FillRectangle(ToD2DRect(lay.headerRc), capBr);
            capBr->Release();
        }
        ID2D1SolidColorBrush* divBr = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(ToD2DColor(pal.divider), &divBr))) {
            const float hy = static_cast<float>(lay.headerRc.bottom) - 0.5f;
            rt->DrawLine(D2D1::Point2F(0.0f, hy), D2D1::Point2F(static_cast<float>(w), hy), divBr, 1.0f);
            const float fy = static_cast<float>(lay.footerDividerRc.top) + 0.5f;
            rt->DrawLine(D2D1::Point2F(0.0f, fy), D2D1::Point2F(static_cast<float>(w), fy), divBr, 1.0f);
            divBr->Release();
        }

        // Programmatic C+ emblem
        DrawProgrammaticCPlusBadgeD2D(rt, st->d2dFactory, lay.iconRc);

        // Circular Close button (hover/press halo + crisp vector X)
        {
            const float cx = 0.5f * static_cast<float>(lay.closeBtnRc.left + lay.closeBtnRc.right);
            const float cy = 0.5f * static_cast<float>(lay.closeBtnRc.top + lay.closeBtnRc.bottom);
            const float r = 0.5f * static_cast<float>(lay.closeBtnRc.right - lay.closeBtnRc.left);
            if (st->hoverBtn == HitButton::CloseX || st->pressedBtn == HitButton::CloseX) {
                const COLORREF halo = (st->pressedBtn == HitButton::CloseX) ? pal.closePress : pal.closeHover;
                ID2D1SolidColorBrush* hbr = nullptr;
                if (SUCCEEDED(rt->CreateSolidColorBrush(ToD2DColor(halo), &hbr))) {
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), hbr);
                    hbr->Release();
                }
            }
            const float arm = static_cast<float>(ScalePx(5, st->dpi));
            const COLORREF xCol = (st->hoverBtn == HitButton::CloseX || st->pressedBtn == HitButton::CloseX)
                ? pal.textPrimary : pal.textMuted;
            ID2D1SolidColorBrush* xbr = nullptr;
            if (SUCCEEDED(rt->CreateSolidColorBrush(ToD2DColor(xCol), &xbr))) {
                const float sw = (std::max)(1.4f, static_cast<float>(ScalePx(15, st->dpi)) / 10.0f);
                rt->DrawLine(D2D1::Point2F(cx - arm, cy - arm), D2D1::Point2F(cx + arm, cy + arm), xbr, sw);
                rt->DrawLine(D2D1::Point2F(cx + arm, cy - arm), D2D1::Point2F(cx - arm, cy + arm), xbr, sw);
                xbr->Release();
            }
        }

        // Elevated rounded status card
        fillRR(lay.cardRc, static_cast<float>(ScalePx(12, st->dpi)), pal.cardBg, pal.cardBorder, 1.0f);

        // Status pill badge + colored dot
        {
            const float br = 0.5f * static_cast<float>(lay.badgeRc.bottom - lay.badgeRc.top);
            fillRR(lay.badgeRc, br, badgeBg, badgeFg, 1.0f);
            const float dotR = (std::max)(2.5f, static_cast<float>(ScalePx(3, st->dpi)));
            const float dotCx = static_cast<float>(lay.badgeRc.left + ScalePx(12, st->dpi));
            const float dotCy = 0.5f * static_cast<float>(lay.badgeRc.top + lay.badgeRc.bottom);
            ID2D1SolidColorBrush* dbr = nullptr;
            if (SUCCEEDED(rt->CreateSolidColorBrush(ToD2DColor(badgeFg), &dbr))) {
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotCx, dotCy), dotR, dotR), dbr);
                dbr->Release();
            }
        }

        // Animated indeterminate pill progress bar while checking
        if (st->checking && lay.progressRc.bottom > lay.progressRc.top) {
            const float pRad = 0.5f * static_cast<float>(lay.progressRc.bottom - lay.progressRc.top);
            fillRR(lay.progressRc, pRad, pal.notesWellBg, pal.cardBorder, 0.0f);

            const float trackL = static_cast<float>(lay.progressRc.left);
            const float trackR = static_cast<float>(lay.progressRc.right);
            const float trackW = trackR - trackL;
            const float segW = trackW * 0.34f;
            const float pos = trackL - segW + (trackW + segW) * st->animPhase;
            const float clL = (std::max)(trackL, pos);
            const float clR = (std::min)(trackR, pos + segW);
            if (clR > clL + 1.0f) {
                ID2D1SolidColorBrush* pbr = nullptr;
                if (SUCCEEDED(rt->CreateSolidColorBrush(ToD2DColor(pal.accent), &pbr))) {
                    rt->FillRoundedRectangle(
                        D2D1::RoundedRect(
                            D2D1::RectF(clL, static_cast<float>(lay.progressRc.top), clR, static_cast<float>(lay.progressRc.bottom)),
                            pRad, pRad),
                        pbr);
                    pbr->Release();
                }
            }
        }

        // Recessed rounded release-notes well
        fillRR(lay.notesFrameRc, static_cast<float>(ScalePx(9, st->dpi)), pal.notesWellBg, pal.cardBorder, 1.0f);

        // Footer buttons: bottom-left chip ("Check Again"), bottom-right primary blue pill & secondary gray pill
        if (st->showRetryBtn) {
            const float rRad = 0.5f * static_cast<float>(lay.retryBtnRc.bottom - lay.retryBtnRc.top);
            const COLORREF rFill = resolveBtnFill(HitButton::Retry, pal.chipBg, pal.chipHover, pal.chipPress);
            fillRR(lay.retryBtnRc, rRad, rFill, pal.border, 1.0f);
        }
        if (st->showOpenBtn) {
            const float pRad = 0.5f * static_cast<float>(lay.openBtnRc.bottom - lay.openBtnRc.top);
            const COLORREF pFill = resolveBtnFill(HitButton::Open, pal.accent, pal.accentHover, pal.accentPress);
            fillRR(lay.openBtnRc, pRad, pFill, pFill, 0.0f);
        }
        {
            const float cRad = 0.5f * static_cast<float>(lay.closeActionBtnRc.bottom - lay.closeActionBtnRc.top);
            const COLORREF cFill = resolveBtnFill(HitButton::CloseAction, pal.secondaryBg, pal.secondaryHover, pal.secondaryPress);
            fillRR(lay.closeActionBtnRc, cRad, cFill, pal.border, 0.0f);
        }

        // Outer subtle rounded window frame stroke
        ID2D1SolidColorBrush* frameBr = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(ToD2DColor(pal.border), &frameBr))) {
            const float cr = static_cast<float>(lay.cornerRadius);
            rt->DrawRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, w - 0.5f, h - 0.5f), cr, cr),
                frameBr, 1.0f);
            frameBr->Release();
        }

        const HRESULT endHr = rt->EndDraw();
        if (SUCCEEDED(endHr)) {
            drewD2D = true;
        } else if (endHr == D2DERR_RECREATE_TARGET) {
            ReleaseD2DResources(st);
        }
    }

    // Minimal GDI fallback if Direct2D render target failed
    if (!drewD2D) {
        HBRUSH winBr = CreateSolidBrush(pal.windowBg);
        FillRect(target, &clientRc, winBr);
        DeleteObject(winBr);
        HBRUSH capBr = CreateSolidBrush(pal.captionBg);
        FillRect(target, &lay.headerRc, capBr);
        DeleteObject(capBr);
        HBRUSH cardBr = CreateSolidBrush(pal.cardBg);
        FillRect(target, &lay.cardRc, cardBr);
        DeleteObject(cardBr);
        HBRUSH wellBr = CreateSolidBrush(pal.notesWellBg);
        FillRect(target, &lay.notesFrameRc, wellBr);
        DeleteObject(wellBr);
        if (st->showOpenBtn) {
            HBRUSH accBr = CreateSolidBrush(resolveBtnFill(HitButton::Open, pal.accent, pal.accentHover, pal.accentPress));
            FillRect(target, &lay.openBtnRc, accBr);
            DeleteObject(accBr);
        }
        HBRUSH secBr = CreateSolidBrush(resolveBtnFill(HitButton::CloseAction, pal.secondaryBg, pal.secondaryHover, pal.secondaryPress));
        FillRect(target, &lay.closeActionBtnRc, secBr);
        DeleteObject(secBr);
        if (st->showRetryBtn) {
            HBRUSH chBr = CreateSolidBrush(resolveBtnFill(HitButton::Retry, pal.chipBg, pal.chipHover, pal.chipPress));
            FillRect(target, &lay.retryBtnRc, chBr);
            DeleteObject(chBr);
        }
    }

    // 2. Crisp ClearType GDI typography over the Direct2D surfaces
    SetBkMode(target, TRANSPARENT);
    HGDIOBJ oldFont = SelectObject(target, st->headerFont);

    // Header title
    SetTextColor(target, pal.textPrimary);
    RECT titleRc = lay.titleRc;
    DrawTextW(target, st->windowTitle.c_str(), -1, &titleRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

    // Status pill label (shifted right of status dot)
    SelectObject(target, st->badgeFont);
    SetTextColor(target, badgeFg);
    RECT badgeTxtRc = lay.badgeRc;
    badgeTxtRc.left += ScalePx(18, st->dpi);
    badgeTxtRc.right -= ScalePx(8, st->dpi);
    DrawTextW(target, st->badgeText.c_str(), -1, &badgeTxtRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

    // Headline
    SelectObject(target, st->headlineFont);
    SetTextColor(target, pal.textPrimary);
    RECT headRc = lay.headlineRc;
    DrawTextW(target, st->headlineText.c_str(), -1, &headRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

    // Metadata line
    SelectObject(target, st->smallFont);
    SetTextColor(target, pal.textMuted);
    RECT metaRc = lay.metaRc;
    DrawTextW(target, st->metaText.c_str(), -1, &metaRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

    // Notes header
    SelectObject(target, st->badgeFont);
    SetTextColor(target, pal.textMuted);
    RECT nhRc = lay.notesTitleRc;
    DrawTextW(target, st->notesHeaderText.c_str(), -1, &nhRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    // Footer button labels
    SelectObject(target, st->buttonFont);
    if (st->showRetryBtn) {
        SetTextColor(target, pal.textPrimary);
        RECT rc = lay.retryBtnRc;
        DrawTextW(target, st->retryBtnText.c_str(), -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    if (st->showOpenBtn) {
        SetTextColor(target, RGB(255, 255, 255));
        RECT rc = lay.openBtnRc;
        DrawTextW(target, st->openBtnText.c_str(), -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    {
        SetTextColor(target, pal.textPrimary);
        RECT rc = lay.closeActionBtnRc;
        DrawTextW(target, st->closeBtnText.c_str(), -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }

    SelectObject(target, oldFont);

    if (memDC && bmp) {
        BitBlt(hdc, 0, 0, w, h, memDC, 0, 0, SRCCOPY);
        SelectObject(memDC, oldBmp);
    }
    if (bmp) DeleteObject(bmp);
    if (memDC) DeleteDC(memDC);
}

void ExecuteButtonAction(HWND hwnd, UpdateDialogState* st, HitButton btn) {
    if (!hwnd || !st) return;
    if (btn == HitButton::CloseX || btn == HitButton::CloseAction) {
        if (st->cancelCtx) st->cancelCtx->Cancel();
        st->doneModal = true;
        DestroyWindow(hwnd);
    } else if (btn == HitButton::Retry && st->showRetryBtn && !st->checking) {
        StartUpdateCheckWorker(st);
    } else if (btn == HitButton::Open && st->showOpenBtn && !st->targetUrl.empty() && IsAllowedReleasePageUrl(st->targetUrl)) {
        ShellExecuteW(hwnd, L"open", st->targetUrl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        st->doneModal = true;
        DestroyWindow(hwnd);
    }
}

LRESULT CALLBACK UpdateDialogWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<UpdateDialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_NCCREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        PaintLauncherDialog(hwnd, hdc, st);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_PRINTCLIENT: {
        PaintLauncherDialog(hwnd, reinterpret_cast<HDC>(wParam), st);
        return 0;
    }
    case WM_TIMER: {
        if (st && wParam == kAnimTimerId && st->checking) {
            st->animPhase += 0.022f;
            if (st->animPhase >= 1.0f) st->animPhase -= 1.0f;
            InvalidateRect(hwnd, &st->layout.progressRc, FALSE);
            return 0;
        }
        break;
    }
    case WM_SETCURSOR: {
        if (st && LOWORD(lParam) == HTCLIENT) {
            POINT pt{};
            if (GetCursorPos(&pt) && ScreenToClient(hwnd, &pt)) {
                const HitButton hit = HitTestLauncherButton(st, pt);
                SetCursor(LoadCursorW(nullptr, hit != HitButton::None ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
        }
        break;
    }
    case WM_MOUSEMOVE: {
        if (!st) break;
        if (!st->mouseTracked) {
            st->mouseTracked = true;
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
        }
        const POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const HitButton hit = HitTestLauncherButton(st, pt);
        if (hit != st->hoverBtn) {
            st->hoverBtn = hit;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE: {
        if (!st) break;
        st->mouseTracked = false;
        if (st->hoverBtn != HitButton::None) {
            st->hoverBtn = HitButton::None;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONDOWN: {
        if (!st) break;
        const POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const HitButton hit = HitTestLauncherButton(st, pt);
        if (hit != HitButton::None) {
            st->pressedBtn = hit;
            SetCapture(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (PtInRect(&st->layout.headerRc, pt)) {
            ReleaseCapture();
            SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
            return 0;
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        if (!st) break;
        if (st->pressedBtn != HitButton::None) {
            const HitButton targetBtn = st->pressedBtn;
            st->pressedBtn = HitButton::None;
            if (GetCapture() == hwnd) ReleaseCapture();
            const POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            const HitButton hit = HitTestLauncherButton(st, pt);
            InvalidateRect(hwnd, nullptr, FALSE);
            if (hit == targetBtn) {
                ExecuteButtonAction(hwnd, st, targetBtn);
            }
            return 0;
        }
        return 0;
    }
    case WM_CAPTURECHANGED: {
        if (st && st->pressedBtn != HitButton::None) {
            st->pressedBtn = HitButton::None;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_KEYDOWN: {
        if (!st) break;
        if (wParam == VK_ESCAPE) {
            ExecuteButtonAction(hwnd, st, HitButton::CloseAction);
            return 0;
        }
        if (wParam == VK_RETURN) {
            if (st->showOpenBtn && !st->targetUrl.empty()) {
                ExecuteButtonAction(hwnd, st, HitButton::Open);
            } else {
                ExecuteButtonAction(hwnd, st, HitButton::CloseAction);
            }
            return 0;
        }
        break;
    }
    case WM_DPICHANGED: {
        if (!st) break;
        const UINT nextDpi = HIWORD(wParam) ? HIWORD(wParam) : LOWORD(wParam);
        if (nextDpi >= 72u && nextDpi <= 480u) {
            st->dpi = nextDpi;
            RebuildDialogFonts(st, st->dpi);
            st->layout = ComputeDialogLayout(st->dpi, st->showOpenBtn, st->showRetryBtn, st->checking);
            const auto* suggested = reinterpret_cast<const RECT*>(lParam);
            const int x = suggested ? suggested->left : 0;
            const int y = suggested ? suggested->top : 0;
            SetWindowPos(hwnd, nullptr, x, y, st->layout.winW, st->layout.winH,
                         SWP_NOZORDER | SWP_NOACTIVATE | (suggested ? 0u : SWP_NOMOVE));
            ApplyRoundedWindowRegion(hwnd, st->layout);
            SyncChildControlsLayout(st);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT: {
        if (!st) break;
        HDC hdc = reinterpret_cast<HDC>(wParam);
        SetTextColor(hdc, st->pal.textBody);
        SetBkColor(hdc, st->pal.notesWellBg);
        return reinterpret_cast<LRESULT>(st->notesBrush);
    }
    case kWmUpdateCheckComplete: {
        std::unique_ptr<CheckResult> res(reinterpret_cast<CheckResult*>(lParam));
        const uint64_t serial = static_cast<uint64_t>(wParam);
        if (st && res && serial == st->checkSerial && res->status != CheckStatus::Canceled) {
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
        KillTimer(hwnd, kAnimTimerId);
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
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = UpdateDialogWndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kDialogClassName;
    RegisterClassExW(&wc);
}

} // namespace

LauncherPalette GetLauncherPalette(bool isDark) noexcept {
    LauncherPalette p{};
    p.isDark = isDark;
    if (isDark) {
        p.windowBg       = RGB(0x21, 0x21, 0x21);
        p.captionBg      = RGB(0x28, 0x28, 0x28);
        p.cardBg         = RGB(0x32, 0x32, 0x32);
        p.notesWellBg    = RGB(0x26, 0x26, 0x26);
        p.border         = RGB(0x3E, 0x3E, 0x3E);
        p.cardBorder     = RGB(0x46, 0x46, 0x46);
        p.divider        = RGB(0x33, 0x33, 0x33);
        p.textPrimary    = RGB(0xFF, 0xFF, 0xFF);
        p.textBody       = RGB(0xE0, 0xE0, 0xE0);
        p.textMuted      = RGB(0x9F, 0x9F, 0x9F);
        p.accent         = RGB(0x21, 0x96, 0xF3);
        p.accentHover    = RGB(0x42, 0xA5, 0xF5);
        p.accentPress    = RGB(0x19, 0x76, 0xD2);
        p.secondaryBg    = RGB(0x52, 0x52, 0x52);
        p.secondaryHover = RGB(0x64, 0x64, 0x64);
        p.secondaryPress = RGB(0x44, 0x44, 0x44);
        p.chipBg         = RGB(0x38, 0x38, 0x38);
        p.chipHover      = RGB(0x48, 0x48, 0x48);
        p.chipPress      = RGB(0x2F, 0x2F, 0x2F);
        p.closeHover     = RGB(0x3C, 0x3C, 0x3C);
        p.closePress     = RGB(0x4E, 0x4E, 0x4E);
        p.success        = RGB(0x4C, 0xAF, 0x50);
        p.successBg      = RGB(0x22, 0x38, 0x26);
        p.warn           = RGB(0xFF, 0xA7, 0x26);
        p.warnBg         = RGB(0x3E, 0x30, 0x1D);
        p.danger         = RGB(0xEF, 0x53, 0x50);
        p.dangerBg       = RGB(0x40, 0x23, 0x23);
        p.infoBg         = RGB(0x1F, 0x33, 0x46);
    } else {
        p.windowBg       = RGB(0xF2, 0xF2, 0xF2);
        p.captionBg      = RGB(0xE9, 0xE9, 0xE9);
        p.cardBg         = RGB(0xFF, 0xFF, 0xFF);
        p.notesWellBg    = RGB(0xF6, 0xF6, 0xF6);
        p.border         = RGB(0xC8, 0xC8, 0xC8);
        p.cardBorder     = RGB(0xDA, 0xDA, 0xDA);
        p.divider        = RGB(0xDF, 0xDF, 0xDF);
        p.textPrimary    = RGB(0x1E, 0x1E, 0x1E);
        p.textBody       = RGB(0x2E, 0x2E, 0x2E);
        p.textMuted      = RGB(0x6E, 0x6E, 0x6E);
        p.accent         = RGB(0x21, 0x96, 0xF3);
        p.accentHover    = RGB(0x1E, 0x88, 0xE5);
        p.accentPress    = RGB(0x15, 0x65, 0xC0);
        p.secondaryBg    = RGB(0xD8, 0xD8, 0xD8);
        p.secondaryHover = RGB(0xC8, 0xC8, 0xC8);
        p.secondaryPress = RGB(0xBA, 0xBA, 0xBA);
        p.chipBg         = RGB(0xE6, 0xE6, 0xE6);
        p.chipHover      = RGB(0xD8, 0xD8, 0xD8);
        p.chipPress      = RGB(0xCA, 0xCA, 0xCA);
        p.closeHover     = RGB(0xD6, 0xD6, 0xD6);
        p.closePress     = RGB(0xC4, 0xC4, 0xC4);
        p.success        = RGB(0x2E, 0x7D, 0x32);
        p.successBg      = RGB(0xE3, 0xF3, 0xE6);
        p.warn           = RGB(0xE6, 0x51, 0x00);
        p.warnBg         = RGB(0xFD, 0xEC, 0xDF);
        p.danger         = RGB(0xD3, 0x2F, 0x2F);
        p.dangerBg       = RGB(0xFC, 0xE4, 0xE4);
        p.infoBg         = RGB(0xE1, 0xF1, 0xFE);
    }
    return p;
}

DialogLayout ComputeDialogLayout(UINT dpi, bool showOpenBtn, bool showRetryBtn, bool checking) noexcept {
    const UINT d = (dpi >= 72u && dpi <= 480u) ? dpi : 96u;
    auto sc = [&](int px) noexcept { return ScalePx(px, d); };

    DialogLayout l{};
    l.winW = sc(520);
    l.winH = sc(366);
    l.cornerRadius = sc(14);

    const int headerH = sc(48);
    const int outerPadX = sc(20);
    l.headerRc = { 0, 0, l.winW, headerH };

    const int iconSide = sc(24);
    const int headerMid = headerH / 2;
    l.iconRc = { outerPadX, headerMid - iconSide / 2, outerPadX + iconSide, headerMid - iconSide / 2 + iconSide };

    const int closeSide = sc(28);
    const int closeRight = l.winW - sc(14);
    l.closeBtnRc = { closeRight - closeSide, headerMid - closeSide / 2, closeRight, headerMid - closeSide / 2 + closeSide };
    l.titleRc = { l.iconRc.right + sc(10), 0, l.closeBtnRc.left - sc(8), headerH };

    const int footerH = sc(58);
    const int footerTop = l.winH - footerH;
    l.footerDividerRc = { 0, footerTop, l.winW, footerTop + 1 };

    l.cardRc = { outerPadX, headerH + sc(14), l.winW - outerPadX, footerTop - sc(14) };

    const int cardInnerL = l.cardRc.left + sc(16);
    const int cardInnerR = l.cardRc.right - sc(16);
    const int badgeW = sc(118);
    const int badgeH = sc(24);
    const int topRowY = l.cardRc.top + sc(14);
    l.badgeRc = { cardInnerR - badgeW, topRowY, cardInnerR, topRowY + badgeH };
    l.headlineRc = { cardInnerL, topRowY - sc(2), l.badgeRc.left - sc(10), topRowY + sc(26) };
    l.metaRc = { cardInnerL, l.headlineRc.bottom + sc(4), cardInnerR, l.headlineRc.bottom + sc(24) };

    int nextY = l.metaRc.bottom + sc(8);
    if (checking) {
        const int progH = (std::max)(4, sc(6));
        l.progressRc = { cardInnerL, nextY, cardInnerR, nextY + progH };
        nextY = l.progressRc.bottom + sc(10);
    } else {
        l.progressRc = { cardInnerL, nextY, cardInnerR, nextY };
    }

    l.notesTitleRc = { cardInnerL, nextY, cardInnerR, nextY + sc(18) };
    l.notesFrameRc = { cardInnerL, l.notesTitleRc.bottom + sc(6), cardInnerR, l.cardRc.bottom - sc(14) };
    l.notesEditRc = {
        l.notesFrameRc.left + sc(10),
        l.notesFrameRc.top + sc(8),
        l.notesFrameRc.right - sc(8),
        l.notesFrameRc.bottom - sc(8)
    };

    const int btnH = sc(32);
    const int btnY = footerTop + (footerH - btnH) / 2;
    const int closeBtnW = sc(96);
    const int openBtnW = sc(162);
    const int retryBtnW = sc(116);
    const int btnGap = sc(10);

    l.closeActionBtnRc = { l.winW - outerPadX - closeBtnW, btnY, l.winW - outerPadX, btnY + btnH };
    if (showOpenBtn) {
        l.openBtnRc = { l.closeActionBtnRc.left - btnGap - openBtnW, btnY, l.closeActionBtnRc.left - btnGap, btnY + btnH };
    } else {
        l.openBtnRc = { l.closeActionBtnRc.left, btnY, l.closeActionBtnRc.left, btnY + btnH };
    }
    if (showRetryBtn) {
        l.retryBtnRc = { outerPadX, btnY, outerPadX + retryBtnW, btnY + btnH };
    } else {
        l.retryBtnRc = { outerPadX, btnY, outerPadX, btnY + btnH };
    }
    return l;
}

bool ParseVersionTag(std::string_view text, VersionTag& out) noexcept {
    out = {};
    if (text.size() < 5u || text.size() > 17u) return false;
    auto parsePart = [&](size_t& pos, int& valOut) noexcept -> bool {
        if (pos >= text.size() || text[pos] < '0' || text[pos] > '9') return false;
        const size_t start = pos;
        int acc = 0;
        while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') {
            if (pos - start >= 5u) return false;
            acc = acc * 10 + (text[pos] - '0');
            ++pos;
        }
        if (pos - start > 1u && text[start] == '0') return false; // reject leading zeros
        if (acc < 0 || acc > 65535) return false;
        valOut = acc;
        return true;
    };
    size_t pos = 0;
    int maj = 0, min = 0, pat = 0;
    if (!parsePart(pos, maj)) return false;
    if (pos >= text.size() || text[pos] != '.') return false;
    ++pos;
    if (!parsePart(pos, min)) return false;
    if (pos >= text.size() || text[pos] != '.') return false;
    ++pos;
    if (!parsePart(pos, pat)) return false;
    if (pos != text.size()) return false;
    out.major = maj;
    out.minor = min;
    out.patch = pat;
    return true;
}

int CompareVersionTags(const VersionTag& a, const VersionTag& b) noexcept {
    if (a.major != b.major) return (a.major < b.major) ? -1 : 1;
    if (a.minor != b.minor) return (a.minor < b.minor) ? -1 : 1;
    if (a.patch != b.patch) return (a.patch < b.patch) ? -1 : 1;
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
        st.pal = GetLauncherPalette(CspPlus::CspPlusHost::IsDarkTheme());
        st.notesBrush = CreateSolidBrush(st.pal.notesWellBg);
        st.dpi = QueryWindowDpi(owner);
        st.layout = ComputeDialogLayout(st.dpi, false, false, true);

        RECT ownerRc{};
        int posX = CW_USEDEFAULT;
        int posY = CW_USEDEFAULT;
        if (owner && GetWindowRect(owner, &ownerRc)) {
            posX = ownerRc.left + ((ownerRc.right - ownerRc.left) - st.layout.winW) / 2;
            posY = ownerRc.top + ((ownerRc.bottom - ownerRc.top) - st.layout.winH) / 2;
        }
        MONITORINFO mi{sizeof(mi)};
        HMONITOR mon = owner ? MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST)
                             : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
        if (GetMonitorInfoW(mon, &mi)) {
            if (posX == CW_USEDEFAULT) {
                posX = mi.rcWork.left + ((mi.rcWork.right - mi.rcWork.left) - st.layout.winW) / 2;
                posY = mi.rcWork.top + ((mi.rcWork.bottom - mi.rcWork.top) - st.layout.winH) / 2;
            }
            posX = std::clamp(posX, static_cast<int>(mi.rcWork.left), (std::max)(static_cast<int>(mi.rcWork.left), static_cast<int>(mi.rcWork.right) - st.layout.winW));
            posY = std::clamp(posY, static_cast<int>(mi.rcWork.top), (std::max)(static_cast<int>(mi.rcWork.top), static_cast<int>(mi.rcWork.bottom) - st.layout.winH));
        }

        const wchar_t* caption = st.zh ? L"CSP Tool PLUS · 检查更新" : L"CSP Tool PLUS · Check for Updates";
        st.hwnd = CreateWindowExW(
            WS_EX_TOOLWINDOW,
            kDialogClassName,
            caption,
            WS_POPUP | WS_CLIPCHILDREN,
            posX, posY, st.layout.winW, st.layout.winH,
            owner,
            nullptr,
            hInst,
            &st);

        if (st.hwnd) {
            const BOOL dark = st.pal.isDark ? TRUE : FALSE;
            DwmSetWindowAttribute(st.hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
            const DWORD cornerPref = DWMWCP_ROUND;
            DwmSetWindowAttribute(st.hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));
            ApplyRoundedWindowRegion(st.hwnd, st.layout);

            RebuildDialogFonts(&st, st.dpi);

            const RECT& nr = st.layout.notesEditRc;
            st.notesEdit = CreateWindowExW(
                0, L"EDIT", L"",
                WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_LEFT | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                nr.left, nr.top,
                (std::max)(1, static_cast<int>(nr.right - nr.left)),
                (std::max)(1, static_cast<int>(nr.bottom - nr.top)),
                st.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCtrlNotes)), hInst, nullptr);
            if (st.notesEdit) {
                SendMessageW(st.notesEdit, WM_SETFONT, reinterpret_cast<WPARAM>(st.bodyFont), TRUE);
                SetWindowTheme(st.notesEdit, st.pal.isDark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
            }

            StartUpdateCheckWorker(&st);

            const bool ownerWasEnabled = (owner && IsWindow(owner) && IsWindowEnabled(owner) != FALSE);
            if (ownerWasEnabled) EnableWindow(owner, FALSE);

            ShowWindow(st.hwnd, SW_SHOWNORMAL);
            UpdateWindow(st.hwnd);

            MSG msg{};
            BOOL gm = 0;
            while (!st.doneModal && (gm = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
                if (msg.message == WM_KEYDOWN && (msg.wParam == VK_ESCAPE || msg.wParam == VK_RETURN)) {
                    SendMessageW(st.hwnd, WM_KEYDOWN, msg.wParam, msg.lParam);
                    continue;
                }
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (gm == 0) {
                PostQuitMessage(static_cast<int>(msg.wParam));
            }

            if (ownerWasEnabled && IsWindow(owner)) {
                EnableWindow(owner, TRUE);
                SetForegroundWindow(owner);
            }

            JoinPreviousWorker(&st);
            DestroyDialogFonts(&st);
            ReleaseD2DResources(&st);
        }

        if (st.notesBrush) DeleteObject(st.notesBrush);
    } catch (...) {
        CspPlus::CspPlusHost::Log("UpdateChecker", "Unexpected exception in ShowUpdateDialog.");
    }

    gDialogOpen.store(false, std::memory_order_release);
}

} // namespace UpdateChecker
