#pragma once
/*
 * UiLanguage.h — Global Plugin UI Language Engine (Header-Only, C++20)
 *
 * Follows the host drawing application's live UI language automatically:
 *   1. UDM PAINT PRO host -> Simplified Chinese (0x0804).
 *   2. Live host menu-bar language detected at startup (Chinese CSP -> 0x0804;
 *      English / Japanese / Korean / other CSP languages -> 0x0409).
 *   3. Fallback before menu load -> Windows user default UI language.
 *
 * Explicit Mode::ZhCN / Mode::EnUS overrides are retained solely for
 * deterministic in-memory unit tests across locales.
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

inline std::atomic<uint16_t>& HostDetectedLangStorage() noexcept {
    static std::atomic<uint16_t> sHostLang{0u};
    return sHostLang;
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

inline void SetHostDetectedLangId(LANGID langId) noexcept {
    HostDetectedLangStorage().store(static_cast<uint16_t>(langId), std::memory_order_release);
}

inline LANGID GetHostDetectedLangId() noexcept {
    return static_cast<LANGID>(HostDetectedLangStorage().load(std::memory_order_acquire));
}

inline void ResetForTests() noexcept {
    ModeStorage().store(static_cast<int>(Mode::Auto), std::memory_order_release);
    IniLoadedStorage().store(false, std::memory_order_release);
    HostIsUdmStorage().store(false, std::memory_order_release);
    HostDetectedLangStorage().store(0u, std::memory_order_release);
}

inline bool ContainsSubstr(const wchar_t* text, const wchar_t* needle) noexcept {
    return text && needle && needle[0] != L'\0' && std::wcsstr(text, needle) != nullptr;
}

inline bool ContainsSubstrIgnoreCaseAscii(const wchar_t* text, const wchar_t* needle) noexcept {
    if (!text || !needle || !needle[0]) return false;
    const size_t nLen = std::wcslen(needle);
    for (const wchar_t* p = text; *p; ++p) {
        size_t i = 0;
        while (i < nLen && p[i] != L'\0' &&
               std::towlower(static_cast<wint_t>(p[i])) == std::towlower(static_cast<wint_t>(needle[i]))) {
            ++i;
        }
        if (i == nLen) return true;
    }
    return false;
}

// Detect CSP/UDM live UI language from a native top-level menu bar caption.
// When `isHelpMenuItem` is true (matched via stable resource ID mainMenuHelpItemId),
// Chinese Help captions ("帮助" / "說明" / "说明") map to 0x0804 and any other
// non-empty localized Help caption (Help / ヘルプ / 도움말 / Aide / Hilfe / ...) maps to 0x0409.
inline LANGID DetectLangIdFromHostMenuTitle(const wchar_t* title, bool isHelpMenuItem = false) noexcept {
    if (!title) return 0u;
    while (*title == L' ' || *title == L'\t' || *title == L'\r' || *title == L'\n') ++title;
    if (!title[0]) return 0u;

    if (isHelpMenuItem) {
        if (ContainsSubstr(title, L"帮助") || ContainsSubstr(title, L"說明") || ContainsSubstr(title, L"说明")) {
            return 0x0804u;
        }
        return 0x0409u;
    }

    static constexpr const wchar_t* kChineseMenuTokens[] = {
        L"帮助", L"說明", L"说明",
        L"滤镜", L"濾鏡",
        L"文件", L"檔案",
        L"编辑", L"編輯",
        L"图层", L"圖層",
        L"窗口", L"視窗",
    };
    for (const wchar_t* tok : kChineseMenuTokens) {
        if (ContainsSubstr(title, tok)) return 0x0804u;
    }

    static constexpr const wchar_t* kNonChineseExactOrPrefix[] = {
        L"Help", L"Filter", L"File", L"Edit", L"Layer", L"Window",
        L"ヘルプ", L"フィルター", L"ファイル", L"ウィンドウ", L"レイヤー",
        L"도움말", L"필터", L"파일", L"레이어",
        L"Aide", L"Filtre", L"Fichier",
        L"Hilfe", L"Datei",
        L"Ayuda", L"Filtro", L"Archivo",
        L"Ajuda", L"Arquivo",
        L"Bantuan", L"วิธีใช้",
    };
    for (const wchar_t* tok : kNonChineseExactOrPrefix) {
        if (ContainsSubstrIgnoreCaseAscii(title, tok)) return 0x0409u;
    }
    return 0u;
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
            const LANGID detected = GetHostDetectedLangId();
            if (detected != 0u) return detected;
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
            const LANGID detected = GetHostDetectedLangId();
            if (detected != 0u) return PRIMARYLANGID(detected) != LANG_CHINESE;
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
