using System;
using System.Drawing;
using System.IO;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

// Detects host Dark/Light preference from Config.sqlite (read-only) and maps it
// onto the CSP 5.x Filter Gallery / Simple Mode modern design token palette.
public static class SetupHostTheme {
    public static SetupPalette FromValues(int themeEnum, int lightDensity, int darkDensity, string brand) {
        if (themeEnum != 1 && themeEnum != 2) return null;
        bool dark = themeEnum == 2;
        string source = (brand ?? "UNIFIED") + " modern 5.x " + (dark ? "dark" : "light") +
            " (host theme=" + themeEnum + ")";
        return dark ? SetupPalette.ModernDark(source) : SetupPalette.ModernLight(source);
    }

    public static SetupPalette Load(string brand) {
        bool udmOnly = String.Equals(brand, "UDM", StringComparison.OrdinalIgnoreCase);
        bool cspOnly = String.Equals(brand, "CSP", StringComparison.OrdinalIgnoreCase);
        string appData = Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData);
        string docs = Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments);
        var candidates = new List<Tuple<string, string>>();
        if (!udmOnly) {
            candidates.Add(Tuple.Create(Path.Combine(appData, @"CELSYSUserData\CELSYS\CLIPStudioPaintVer1_5_0\Preference\Config.sqlite"), "CSP"));
            candidates.Add(Tuple.Create(Path.Combine(docs, @"CELSYS\CLIPStudioPaintVer1_5_0\Preference\Config.sqlite"), "CSP"));
        }
        if (!cspOnly) {
            candidates.Add(Tuple.Create(Path.Combine(docs, @"Unicorn\UDMPaintVer1_5_0\Preference\Config.sqlite"), "UDM"));
        }
        foreach (var item in candidates) {
            int theme, light, dark;
            if (Read(item.Item1, out theme, out light, out dark)) {
                SetupPalette value = FromValues(theme, light, dark, item.Item2);
                if (value != null) { value.Source = item.Item1 + "; " + value.Source; return value; }
            }
        }
        return SetupPalette.ModernDark("CSP 5.x filter gallery dark default");
    }

    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.Cdecl)]
    static extern int sqlite3_open_v2(byte[] filename, out IntPtr db, int flags, IntPtr vfs);
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.Cdecl)]
    static extern int sqlite3_close(IntPtr db);
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.Cdecl)]
    static extern int sqlite3_busy_timeout(IntPtr db, int ms);
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.Cdecl)]
    static extern int sqlite3_prepare_v2(IntPtr db, byte[] sql, int length, out IntPtr statement, IntPtr tail);
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.Cdecl)]
    static extern int sqlite3_step(IntPtr statement);
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.Cdecl)]
    static extern int sqlite3_column_type(IntPtr statement, int column);
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.Cdecl)]
    static extern long sqlite3_column_int64(IntPtr statement, int column);
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.Cdecl)]
    static extern int sqlite3_finalize(IntPtr statement);

    static byte[] Utf8(string text) { return Encoding.UTF8.GetBytes(text + "\0"); }

    internal static bool Read(string path, out int theme, out int light, out int dark) {
        theme = light = dark = 0;
        IntPtr db = IntPtr.Zero, statement = IntPtr.Zero;
        try {
            var file = new FileInfo(path);
            if (!file.Exists || file.Length < 100 || file.Length > 8 * 1024 * 1024) return false;
            if (sqlite3_open_v2(Utf8(path), out db, 1, IntPtr.Zero) != 0) return false;
            sqlite3_busy_timeout(db, 40);
            const string sql = "SELECT ApplicationThemeColor, ApplicationThemeColorLightDensity, ApplicationThemeColorDarkDensity FROM Interface ORDER BY _PW_ID DESC LIMIT 1";
            if (sqlite3_prepare_v2(db, Utf8(sql), -1, out statement, IntPtr.Zero) != 0 || sqlite3_step(statement) != 100) return false;
            int[] values = new int[3];
            for (int i = 0; i < 3; i++) {
                int type = sqlite3_column_type(statement, i);
                if (type == 5 && i > 0) { values[i] = 0; continue; }
                if (type != 1) return false;
                long value = sqlite3_column_int64(statement, i);
                if (value < Int32.MinValue || value > Int32.MaxValue) return false;
                values[i] = (int)value;
            }
            theme = values[0]; light = values[1]; dark = values[2];
            return true;
        } catch {
            return false;
        } finally {
            if (statement != IntPtr.Zero) sqlite3_finalize(statement);
            if (db != IntPtr.Zero) sqlite3_close(db);
        }
    }
}
