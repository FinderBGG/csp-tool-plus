/*
 * CspPlusHost.cpp — Host Window, Canvas, Language, Theme, Config & Diagnostics
 *
 * Implements CspPlus::CspPlusHost from the frozen Wave 0 contract
 * (CspPlusCoreApi.h) with zero third-party UI/runtime dependencies.
 */

#include "CspPlusCoreApi.h"
#include "CspPlusInternal.h"
#include "HostProfileSession.h"
#include "HostProfileV2Loader.h"
#include "NativeSkin.h"
#include "UiLanguage.h"

#include <commctrl.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#pragma comment(lib, "comctl32.lib")

namespace CspPlus {
namespace {

SRWLOCK gLogLock = SRWLOCK_INIT;
wchar_t gLogPath[32768]{};
INIT_ONCE gLogInitOnce = INIT_ONCE_STATIC_INIT;

std::mutex gConfigOverrideMutex;
std::wstring gConfigIniOverride;

std::atomic<HWND> gSubclassedMainHwnd{nullptr};
constexpr UINT_PTR kMainWindowSubclassId = 0x504C5553u; // 'PLUS'

void EnsureDirectoryTree(const std::wstring& dir) noexcept {
    if (dir.empty()) return;
    size_t pos = 0;
    if (dir.size() >= 3 && dir[1] == L':' && (dir[2] == L'\\' || dir[2] == L'/')) {
        pos = 3;
    }
    while (pos < dir.size()) {
        size_t next = dir.find_first_of(L"\\/", pos);
        if (next == std::wstring::npos) {
            CreateDirectoryW(dir.c_str(), nullptr);
            break;
        }
        std::wstring sub = dir.substr(0, next);
        if (!sub.empty()) {
            CreateDirectoryW(sub.c_str(), nullptr);
        }
        pos = next + 1;
    }
}

std::wstring GetLocalAppDataDir() {
    std::vector<wchar_t> buf(32768, L'\0');
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf.data(), static_cast<DWORD>(buf.size()));
    if (!n || n >= buf.size() - 128) return {};
    return std::wstring(buf.data(), n);
}

BOOL CALLBACK InitLogPathOnce(PINIT_ONCE, PVOID, PVOID*) {
    try {
        std::wstring dir = GetLocalAppDataDir();
        if (!dir.empty()) {
            dir += L"\\CSPPlus\\logs";
            EnsureDirectoryTree(dir);
            std::wstring full = dir + L"\\cspplus-core.log";
            if (full.size() < _countof(gLogPath)) {
                wcscpy_s(gLogPath, full.c_str());
                return TRUE;
            }
        }
        // Fallback beside CSPPlusCore.dll
        HMODULE mod = CspPlusHooks::GetCoreModule();
        std::vector<wchar_t> buf(32768, L'\0');
        const DWORD n = GetModuleFileNameW(mod, buf.data(), static_cast<DWORD>(buf.size()));
        if (n > 0 && n < buf.size() - 32) {
            buf[n] = L'\0';
            if (wchar_t* slash = wcsrchr(buf.data(), L'\\')) {
                slash[1] = L'\0';
                std::wstring full = std::wstring(buf.data()) + L"cspplus-core.log";
                if (full.size() < _countof(gLogPath)) {
                    wcscpy_s(gLogPath, full.c_str());
                }
            }
        }
    } catch (...) {
    }
    return TRUE;
}

LRESULT CALLBACK MainWindowSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR uIdSubclass, DWORD_PTR) {
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, MainWindowSubclassProc, uIdSubclass);
        HWND expected = hwnd;
        gSubclassedMainHwnd.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
        return DefSubclassProc(hwnd, msg, wParam, lParam);
    }

    if (msg == WM_MOUSEMOVE || msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP ||
        msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP || msg == WM_MBUTTONDOWN ||
        msg == WM_MBUTTONUP || msg == WM_MOUSEWHEEL) {
        MSG wrapped{};
        wrapped.hwnd = hwnd;
        wrapped.message = msg;
        wrapped.wParam = wParam;
        wrapped.lParam = lParam;
        wrapped.time = static_cast<DWORD>(GetMessageTime());
        const DWORD pt = GetMessagePos();
        wrapped.pt.x = static_cast<LONG>(static_cast<short>(LOWORD(pt)));
        wrapped.pt.y = static_cast<LONG>(static_cast<short>(HIWORD(pt)));
        (void)CspPlusModules::TrackCustomAdjustmentCanvasMouse(wrapped);
    }

    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

COLORREF AdjustLuma(COLORREF c, int delta) noexcept {
    auto clamp = [](int v) noexcept -> BYTE {
        return static_cast<BYTE>(v < 0 ? 0 : (v > 255 ? 255 : v));
    };
    return RGB(
        clamp(static_cast<int>(GetRValue(c)) + delta),
        clamp(static_cast<int>(GetGValue(c)) + delta),
        clamp(static_cast<int>(GetBValue(c)) + delta));
}

} // namespace

HWND CspPlusHost::GetNativeWindowHandle() noexcept {
    const uintptr_t base = CspPlusHooks::GetBaseAddr();
    if (!base) return nullptr;

    uintptr_t hwndGlobalAddr = 0;
    if (void* resolved = CspPlusAddresses::ResolveDataRef("nativeWindowHandleGlobal")) {
        hwndGlobalAddr = reinterpret_cast<uintptr_t>(resolved);
    } else if (void* coreAddr = CspPlusAddresses::GetCoreAddress("CSPInfo_NativeWindowHandle")) {
        hwndGlobalAddr = reinterpret_cast<uintptr_t>(coreAddr);
    } else if (CspHost::IsSelected()) {
        try {
            const uintptr_t rva = CspHost::Rva(89543072u); // canonical 5.1.0 nativeWindowHandleGlobal
            if (rva) hwndGlobalAddr = base + rva;
        } catch (...) {
        }
    }

    if (hwndGlobalAddr) {
        HWND hwnd = nullptr;
        if (CspPlusHooks::TryGetValue<HWND>(hwndGlobalAddr, &hwnd) && hwnd != nullptr && IsWindow(hwnd)) {
            return hwnd;
        }
    }
    return nullptr;
}

bool CspPlusHost::EnsureMainWindowSubclass() noexcept {
    HWND mainHwnd = GetNativeWindowHandle();
    if (!mainHwnd || !IsWindow(mainHwnd)) return false;

    DWORD pid = 0;
    const DWORD tid = GetWindowThreadProcessId(mainHwnd, &pid);
    if (!tid || pid != GetCurrentProcessId() || tid != GetCurrentThreadId()) {
        return gSubclassedMainHwnd.load(std::memory_order_acquire) == mainHwnd;
    }

    if (gSubclassedMainHwnd.load(std::memory_order_acquire) == mainHwnd) {
        return true;
    }
    if (SetWindowSubclass(mainHwnd, MainWindowSubclassProc, kMainWindowSubclassId, 0) != FALSE) {
        gSubclassedMainHwnd.store(mainHwnd, std::memory_order_release);
        return true;
    }
    return false;
}

bool CspPlusHost::GetCurrentProjCanvasSize(uint32_t* outWidth, uint32_t* outHeight) noexcept {
    if (outWidth) *outWidth = 0;
    if (outHeight) *outHeight = 0;
    if (!outWidth || !outHeight) return false;

    void* globalAddr = CspPlusAddresses::ResolveDataRef("canvasSizeGlobal");
    if (!globalAddr) {
        globalAddr = CspPlusAddresses::GetCoreAddress("CSPInfo_CanvasSize");
    }
    if (!globalAddr) return false;

    // Safely dereference host document root pointer chain using CspPlusHooks::TryGetValue.
    uintptr_t p0 = 0;
    if (!CspPlusHooks::TryGetValue<uintptr_t>(globalAddr, &p0) || !p0) return false;
    uintptr_t p1 = 0;
    if (!CspPlusHooks::TryGetValue<uintptr_t>(p0 + 0x08u, &p1) || !p1) return false;
    uint32_t dims[2]{};
    if (!CspPlusHooks::TryGetValue<uint32_t>(p1 + 0x10u, &dims[0]) ||
        !CspPlusHooks::TryGetValue<uint32_t>(p1 + 0x14u, &dims[1])) {
        return false;
    }
    if (dims[0] == 0 || dims[1] == 0 || dims[0] > 100000u || dims[1] > 100000u) {
        return false;
    }
    *outWidth = dims[0];
    *outHeight = dims[1];
    return true;
}

LANGID CspPlusHost::GetHostLanguage() noexcept {
    if (!UiLanguage::IsIniLoaded()) {
        const std::wstring iniPath = GetConfigIniPathString();
        if (!iniPath.empty()) {
            UiLanguage::LoadFromIni(iniPath.c_str());
        }
    }
    const auto fam = CspPlusAddresses::Family();
    const bool isUdm = (fam == CspProfileV2::HostFamily::UdmPro ||
                        fam == CspProfileV2::HostFamily::UdmEx ||
                        CspHost::IsUdm405());
    UiLanguage::SetHostIsUdm(isUdm);
    return UiLanguage::ResolveLangId(isUdm);
}

NativeThemeColors CspPlusHost::GetNativeThemeColors() noexcept {
    NativeThemeColors out{};
    if (NativeSkin::base != nullptr && NativeSkin::HasBinding()) {
        NativeSkin::Color panel{};
        NativeSkin::Color text{};
        NativeSkin::Color ctrl{};
        if (NativeSkin::Palette(6, panel) && NativeSkin::Palette(7, text)) {
            out.panelBg = NativeSkin::ToRGB(panel);
            out.textPrimary = NativeSkin::ToRGB(text);
            const int luma = (static_cast<int>(GetRValue(out.panelBg)) * 299 +
                              static_cast<int>(GetGValue(out.panelBg)) * 587 +
                              static_cast<int>(GetBValue(out.panelBg)) * 114) / 1000;
            out.isDark = (luma < 128);
            out.windowBg = AdjustLuma(out.panelBg, out.isDark ? -12 : 8);
            if (NativeSkin::Palette(20, ctrl)) {
                out.controlBg = NativeSkin::ToRGB(ctrl);
            } else {
                out.controlBg = AdjustLuma(out.panelBg, out.isDark ? 16 : -10);
            }
            out.textMuted = AdjustLuma(out.textPrimary, out.isDark ? -52 : 52);
            out.border = AdjustLuma(out.panelBg, out.isDark ? 34 : -38);
            out.accent = out.isDark ? RGB(0x46, 0x82, 0xB4) : RGB(0x21, 0x76, 0xD2);
            return out;
        }
    }
    return out;
}

bool CspPlusHost::IsDarkTheme() noexcept {
    return GetNativeThemeColors().isDark;
}

std::wstring CspPlusHost::GetConfigIniPathString() {
    {
        std::lock_guard<std::mutex> lock(gConfigOverrideMutex);
        if (!gConfigIniOverride.empty()) {
            return gConfigIniOverride;
        }
    }
    const std::wstring localApp = GetLocalAppDataDir();
    if (!localApp.empty()) {
        const std::wstring appDataIni = localApp + L"\\CSPPlus\\CSPMOD-Idle.ini";
        if (GetFileAttributesW(appDataIni.c_str()) != INVALID_FILE_ATTRIBUTES) {
            return appDataIni;
        }
    }
    std::wstring installDir = GetHostInstallDirString();
    if (!installDir.empty()) {
        if (installDir.back() != L'\\') installDir.push_back(L'\\');
        const std::wstring installIni = installDir + L"CSPMOD-Idle.ini";
        if (GetFileAttributesW(installIni.c_str()) != INVALID_FILE_ATTRIBUTES) {
            return installIni;
        }
    }
    if (!localApp.empty()) {
        EnsureDirectoryTree(localApp + L"\\CSPPlus");
        return localApp + L"\\CSPPlus\\CSPMOD-Idle.ini";
    }
    return L"CSPMOD-Idle.ini";
}

bool CspPlusHost::GetConfigIniPath(wchar_t* outPath, size_t capacityChars) noexcept {
    if (!outPath || capacityChars == 0) return false;
    outPath[0] = L'\0';
    try {
        const std::wstring path = GetConfigIniPathString();
        if (path.empty() || path.size() >= capacityChars) return false;
        std::memcpy(outPath, path.c_str(), (path.size() + 1) * sizeof(wchar_t));
        return true;
    } catch (...) {
        return false;
    }
}

std::wstring CspPlusHost::GetHostInstallDirString() {
    std::vector<wchar_t> buf(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (!n || n >= buf.size()) return {};
    buf[n] = L'\0';
    wchar_t* slash = wcsrchr(buf.data(), L'\\');
    if (!slash) return {};
    *slash = L'\0';
    return std::wstring(buf.data());
}

bool CspPlusHost::GetHostInstallDir(wchar_t* outDir, size_t capacityChars) noexcept {
    if (!outDir || capacityChars == 0) return false;
    outDir[0] = L'\0';
    try {
        const std::wstring dir = GetHostInstallDirString();
        if (dir.empty() || dir.size() >= capacityChars) return false;
        std::memcpy(outDir, dir.c_str(), (dir.size() + 1) * sizeof(wchar_t));
        return true;
    } catch (...) {
        return false;
    }
}

void CspPlusHost::Log(const char* category, const char* message) noexcept {
    const DWORD savedErr = GetLastError();
    if (!message || !*message) {
        SetLastError(savedErr);
        return;
    }
    InitOnceExecuteOnce(&gLogInitOnce, InitLogPathOnce, nullptr, nullptr);
    if (!gLogPath[0]) {
        SetLastError(savedErr);
        return;
    }
    AcquireSRWLockExclusive(&gLogLock);
    WIN32_FILE_ATTRIBUTE_DATA attr{};
    if (GetFileAttributesExW(gLogPath, GetFileExInfoStandard, &attr) &&
        (attr.nFileSizeHigh != 0 || attr.nFileSizeLow >= 2u * 1024u * 1024u)) {
        bool rotated = false;
        try {
            std::wstring backup(gLogPath);
            backup += L".1";
            rotated = MoveFileExW(gLogPath, backup.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE;
        } catch (...) {
            rotated = false;
        }
        if (!rotated) {
            ReleaseSRWLockExclusive(&gLogLock);
            SetLastError(savedErr);
            return;
        }
    }

    SYSTEMTIME st{};
    GetSystemTime(&st);
    char line[2048]{};
    const char* cat = (category && *category) ? category : "Core";
    int len = _snprintf_s(
        line, sizeof(line), _TRUNCATE,
        "%04u-%02u-%02uT%02u:%02u:%02uZ pid=%lu [%s] %.1700s\r\n",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
        static_cast<unsigned long>(GetCurrentProcessId()),
        cat,
        message);
    if (len < 0) len = static_cast<int>(std::strlen(line));

    HANDLE h = CreateFileW(
        gLogPath,
        FILE_APPEND_DATA,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(h, line, static_cast<DWORD>(len), &written, nullptr);
        CloseHandle(h);
    }
    ReleaseSRWLockExclusive(&gLogLock);
    SetLastError(savedErr);
}

void CspPlusHost::Logf(const char* category, const char* fmt, ...) noexcept {
    if (!fmt || !*fmt) return;
    char buf[1800]{};
    va_list args;
    va_start(args, fmt);
    _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, args);
    va_end(args);
    Log(category, buf);
}

int CspPlusHost::ShowNativeMessage(HWND owner, const wchar_t* text, const wchar_t* title, UINT flags) noexcept {
    const UINT buttons = flags & MB_TYPEMASK;
    if (buttons != MB_OK && buttons != MB_OKCANCEL) return 0;
    unsigned kind = 2u; // Information
    switch (flags & MB_ICONMASK) {
    case MB_ICONQUESTION: kind = 3u; break;
    case MB_ICONWARNING:  kind = 4u; break;
    case MB_ICONERROR:    kind = 5u; break;
    default:              kind = 2u; break;
    }
    return CspPlusInternal::ShowNativeMessageBoxOwned(
        owner,
        title ? title : L"",
        text ? text : L"",
        kind,
        buttons == MB_OKCANCEL);
}

} // namespace CspPlus

namespace CspPlusInternal {

void SetConfigIniPathOverrideForTests(const wchar_t* iniPath) {
    std::lock_guard<std::mutex> lock(CspPlus::gConfigOverrideMutex);
    CspPlus::gConfigIniOverride = iniPath ? iniPath : L"";
}

void ClearConfigIniPathOverrideForTests() {
    std::lock_guard<std::mutex> lock(CspPlus::gConfigOverrideMutex);
    CspPlus::gConfigIniOverride.clear();
}

} // namespace CspPlusInternal
