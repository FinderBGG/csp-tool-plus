using System;
using System.Globalization;

public enum AppLanguage {
    ZhCN,
    En
}

public static class SetupLang {
    static AppLanguage current = DetectSystemLanguage();

    public static event EventHandler LanguageChanged;

    public static AppLanguage Current {
        get { return current; }
        set {
            if (current == value) return;
            current = value;
            var handler = LanguageChanged;
            if (handler != null) handler(null, EventArgs.Empty);
        }
    }

    public static bool IsEnglish { get { return current == AppLanguage.En; } }

    public static string Code { get { return current == AppLanguage.En ? "en" : "zh"; } }

    public static AppLanguage DetectSystemLanguage() {
        try {
            var ui = CultureInfo.CurrentUICulture;
            if (ui != null && !String.IsNullOrEmpty(ui.Name))
                return DetectFromCultureName(ui.Name);
            var installed = CultureInfo.InstalledUICulture;
            if (installed != null && !String.IsNullOrEmpty(installed.Name))
                return DetectFromCultureName(installed.Name);
        } catch { }
        return AppLanguage.En;
    }

    public static AppLanguage DetectFromCultureName(string cultureName) {
        if (String.IsNullOrWhiteSpace(cultureName)) return AppLanguage.En;
        string trimmed = cultureName.Trim();
        if (trimmed.Equals("zh", StringComparison.OrdinalIgnoreCase) ||
            trimmed.StartsWith("zh-", StringComparison.OrdinalIgnoreCase) ||
            trimmed.StartsWith("zh_", StringComparison.OrdinalIgnoreCase))
            return AppLanguage.ZhCN;
        return AppLanguage.En;
    }

    public static bool TryParseCode(string code, out AppLanguage language) {
        language = AppLanguage.En;
        if (String.IsNullOrWhiteSpace(code)) return false;
        string v = code.Trim().ToLowerInvariant();
        if (v == "zh" || v == "zh-cn" || v == "zh-hans" || v == "cn" || v == "chinese") {
            language = AppLanguage.ZhCN;
            return true;
        }
        if (v == "en" || v == "en-us" || v == "en-gb" || v == "english") {
            language = AppLanguage.En;
            return true;
        }
        return false;
    }

    public static void Toggle() {
        Current = IsEnglish ? AppLanguage.ZhCN : AppLanguage.En;
    }

    public static string T(string zh, string en) {
        return IsEnglish ? en : zh;
    }

    public static string F(string zhFmt, string enFmt, params object[] args) {
        return String.Format(IsEnglish ? CultureInfo.InvariantCulture : CultureInfo.CurrentCulture,
            IsEnglish ? enFmt : zhFmt, args);
    }

    // Shared canonical phrases used across Runner / Engine / SetupForm
    public const string CheckSupportedZh = "检查结果：支持当前主程序。";
    public const string CheckUnsupportedZh = "检查结果：不支持当前主程序。";
    public const string CheckSupportedEn = "Check result: This host application is supported.";
    public const string CheckUnsupportedEn = "Check result: This host application is not supported.";

    public static string CheckSupportedLine { get { return T(CheckSupportedZh, CheckSupportedEn); } }
    public static string CheckUnsupportedLine { get { return T(CheckUnsupportedZh, CheckUnsupportedEn); } }

    public static string AdminBadge { get { return T("管理员", "Admin"); } }
    public static string StatusPending { get { return T("待检查", "Not Checked"); } }
    public static string StatusChecking { get { return T("检查中…", "Checking…"); } }
    public static string StatusSupported { get { return T("支持当前主程序", "Supported"); } }
    public static string StatusUnsupported { get { return T("不支持当前主程序", "Not Supported"); } }
    public static string StatusCheckIncomplete { get { return T("检查未完成", "Check Failed"); } }

    public static string OkLabel { get { return T("确定", "OK"); } }
    public static string CancelLabel { get { return T("取消", "Cancel"); } }
    public static string YesLabel { get { return T("是", "Yes"); } }
    public static string NoLabel { get { return T("否", "No"); } }

    // Language switch label in About dialog bottom-left corner
    public static string AboutLangSwitchLabel { get { return IsEnglish ? "English / 中文" : "简体中文 / EN"; } }
    public static string AboutLangSwitchAccessible { get { return T("切换界面语言（简体中文 / English）", "Switch language (English / Chinese)"); } }
}
