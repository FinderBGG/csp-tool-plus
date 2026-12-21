#pragma once
/*
 * UiLanguage.h — Global Plugin UI Language Engine (Header-Only, C++20)
 *
 * Provides process-wide UI language selection across CSPPlusCore.dll and
 * standalone unit-test binaries without requiring extra link dependencies.
 *
 * Modes:
 *   Auto (0) : Follow host/OS UI language (Simplified Chinese on zh-* OS or
 *              default UDM host; English on all other OS locales).
 *   ZhCN (1) : Force Simplified Chinese (0x0804).
 *   EnUS (2) : Force English (0x0409).
 *
 * Persistence:
 *   [UI]
 *   Language=auto | zh-CN | en-US
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <cstddef>
#include <cwchar>
#include <cwctype>

namespace CspPlus::UiLanguage {

enum class Mode : int {
    Auto = 0,
    ZhCN = 1,
    EnUS = 2,
};

inline std::atomic<int>& ModeStorage() noexcept {
    static std::atomic<int> sMode{static_cast<int>(Mode::Auto)};
    return sMode;
}

inline std::atomic<bool>& IniLoadedStorage() noexcept {
    static std::atomic<bool> sLoaded{false};
    return sLoaded;
}

inline std::atomic<bool>& HostIsUdmStorage() noexcept {
    static std::atomic<bool> sIsUdm{false};
    return sIsUdm;
}

inline Mode SanitizeMode(int raw) noexcept {
    if (raw == static_cast<int>(Mode::ZhCN)) return Mode::ZhCN;
    if (raw == static_cast<int>(Mode::EnUS)) return Mode::EnUS;
    return Mode::Auto;
}

inline Mode GetMode() noexcept {
    return SanitizeMode(ModeStorage().load(std::memory_order_acquire));
}

inline void SetMode(Mode mode) noexcept {
    ModeStorage().store(static_cast<int>(SanitizeMode(static_cast<int>(mode))), std::memory_order_release);
    IniLoadedStorage().store(true, std::memory_order_release);
}

inline bool IsIniLoaded() noexcept {
    return IniLoadedStorage().load(std::memory_order_acquire);
}

inline void SetHostIsUdm(bool isUdm) noexcept {
    HostIsUdmStorage().store(isUdm, std::memory_order_release);
}

inline bool IsHostUdm() noexcept {
    return HostIsUdmStorage().load(std::memory_order_acquire);
}

inline void ResetForTests() noexcept {
    ModeStorage().store(static_cast<int>(Mode::Auto), std::memory_order_release);
    IniLoadedStorage().store(false, std::memory_order_release);
    HostIsUdmStorage().store(false, std::memory_order_release);
}

inline bool EqualsIgnoreCaseAscii(const wchar_t* a, size_t aLen, const wchar_t* b) noexcept {
    if (!a || !b) return false;
    size_t i = 0;
    while (i < aLen && b[i] != L'\0') {
        if (std::towlower(static_cast<wint_t>(a[i])) != std::towlower(static_cast<wint_t>(b[i]))) {
            return false;
        }
        ++i;
    }
    return i == aLen && b[i] == L'\0';
}

inline bool StartsWithIgnoreCaseAscii(const wchar_t* a, size_t aLen, const wchar_t* prefix) noexcept {
    if (!a || !prefix) return false;
    size_t i = 0;
    while (prefix[i] != L'\0') {
        if (i >= aLen) return false;
        if (std::towlower(static_cast<wint_t>(a[i])) != std::towlower(static_cast<wint_t>(prefix[i]))) {
            return false;
        }
        ++i;
    }
    return true;
}

inline Mode ParseMode(const wchar_t* text) noexcept {
    if (!text) return Mode::Auto;
    while (*text == L' ' || *text == L'\t' || *text == L'\r' || *text == L'\n') ++text;
    size_t len = std::wcslen(text);
    while (len > 0 && (text[len - 1] == L' ' || text[len - 1] == L'\t' ||
                       text[len - 1] == L'\r' || text[len - 1] == L'\n')) {
        --len;
    }
    if (len == 0) return Mode::Auto;
    if (EqualsIgnoreCaseAscii(text, len, L"auto") ||
        EqualsIgnoreCaseAscii(text, len, L"system") ||
        EqualsIgnoreCaseAscii(text, len, L"default") ||
        EqualsIgnoreCaseAscii(text, len, L"0")) {
        return Mode::Auto;
    }
    if (EqualsIgnoreCaseAscii(text, len, L"zh") ||
        EqualsIgnoreCaseAscii(text, len, L"zh-cn") ||
        EqualsIgnoreCaseAscii(text, len, L"zh_cn") ||
        EqualsIgnoreCaseAscii(text, len, L"zh-hans") ||
        EqualsIgnoreCaseAscii(text, len, L"cn") ||
        EqualsIgnoreCaseAscii(text, len, L"1") ||
        StartsWithIgnoreCaseAscii(text, len, L"zh-") ||
        StartsWithIgnoreCaseAscii(text, len, L"zh_")) {
        return Mode::ZhCN;
    }
    if (EqualsIgnoreCaseAscii(text, len, L"en") ||
        EqualsIgnoreCaseAscii(text, len, L"en-us") ||
        EqualsIgnoreCaseAscii(text, len, L"en_us") ||
        EqualsIgnoreCaseAscii(text, len, L"en-gb") ||
        EqualsIgnoreCaseAscii(text, len, L"english") ||
        EqualsIgnoreCaseAscii(text, len, L"2") ||
        StartsWithIgnoreCaseAscii(text, len, L"en-") ||
        StartsWithIgnoreCaseAscii(text, len, L"en_")) {
        return Mode::EnUS;
    }
    return Mode::Auto;
}

inline const wchar_t* ModeToIniValue(Mode mode) noexcept {
    switch (SanitizeMode(static_cast<int>(mode))) {
    case Mode::ZhCN: return L"zh-CN";
    case Mode::EnUS: return L"en-US";
    case Mode::Auto:
    default:         return L"auto";
    }
}

inline Mode ReadFromIni(const wchar_t* iniPath) noexcept {
    if (!iniPath || !iniPath[0]) return Mode::Auto;
    wchar_t buf[64]{};
    GetPrivateProfileStringW(L"UI", L"Language", L"auto", buf, 64, iniPath);
    return ParseMode(buf);
}

inline Mode LoadFromIni(const wchar_t* iniPath) noexcept {
    const Mode mode = ReadFromIni(iniPath);
    SetMode(mode);
    return mode;
}

inline bool SaveToIni(const wchar_t* iniPath, Mode mode) noexcept {
    const Mode clean = SanitizeMode(static_cast<int>(mode));
    SetMode(clean);
    if (!iniPath || !iniPath[0]) return false;
    return WritePrivateProfileStringW(L"UI", L"Language", ModeToIniValue(clean), iniPath) != FALSE;
}

inline LANGID ResolveLangId(bool isUdmHost) noexcept {
    switch (GetMode()) {
    case Mode::ZhCN:
        return 0x0804u;
    case Mode::EnUS:
        return 0x0409u;
    case Mode::Auto:
    default:
        if (isUdmHost) return 0x0804u;
        {
            const LANGID uiLang = GetUserDefaultUILanguage();
            return uiLang != 0 ? uiLang : 0x0409u;
        }
    }
}

inline LANGID ResolveLangId() noexcept {
    return ResolveLangId(IsHostUdm());
}

inline bool IsEnglish(bool isUdmHost) noexcept {
    switch (GetMode()) {
    case Mode::EnUS:
        return true;
    case Mode::ZhCN:
        return false;
    case Mode::Auto:
    default:
        if (isUdmHost) return false;
        {
            const LANGID uiLang = GetUserDefaultUILanguage();
            return PRIMARYLANGID(uiLang) != LANG_CHINESE;
        }
    }
}

inline bool IsEnglish() noexcept {
    return IsEnglish(IsHostUdm());
}

inline const wchar_t* Pick(const wchar_t* zh, const wchar_t* en) noexcept {
    return IsEnglish() ? en : zh;
}

inline const char* PickA(const char* zh, const char* en) noexcept {
    return IsEnglish() ? en : zh;
}

} // namespace CspPlus::UiLanguage
