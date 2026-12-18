using System;
using System.Drawing;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;
using System.IO.Compression;
using System.Text;

public sealed class SetupBrand {
    public string Brand, ProductName, Version, IconResource;
    public string IconSource { get; private set; }

    [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    static extern uint PrivateExtractIconsW(string file, int index, int width, int height, IntPtr[] icons, uint[] ids, uint count, uint flags);

    [DllImport("user32.dll"), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    static extern bool DestroyIcon(IntPtr icon);

    public static SetupBrand Current() {
        string brand = Value("Brand", "UNIFIED");
        if (brand != "CSP" && brand != "UDM") brand = "UNIFIED";
        string defaultProduct = "CSP Tool PLUS";
        return new SetupBrand {
            Brand = brand,
            ProductName = Value("ProductName", defaultProduct),
            Version = Value("Version", PackageIdentity.Release),
            IconResource = Value("IconResource", "setup.ico")
        };
    }

    static string Value(string name, string fallback) {
        var field = typeof(PackageIdentity).GetField(name, BindingFlags.Public | BindingFlags.Static);
        string value = field == null ? null : field.GetValue(null) as string;
        return String.IsNullOrWhiteSpace(value) ? fallback : value;
    }

    public Icon LoadIcon() {
        if (Brand == Current().Brand) try {
            var handles = new IntPtr[1];
            try {
                if (PrivateExtractIconsW(Assembly.GetExecutingAssembly().Location, 0, 256, 256, handles, new uint[1], 1, 0) == 1 && handles[0] != IntPtr.Zero)
                    using (var source = Icon.FromHandle(handles[0])) { IconSource = "self Win32 icon"; return (Icon)source.Clone(); }
            } finally {
                if (handles[0] != IntPtr.Zero) DestroyIcon(handles[0]);
            }
        } catch { }
        try {
            using (var stream = Assembly.GetExecutingAssembly().GetManifestResourceStream(IconResource))
                if (stream != null)
                    using (var source = new Icon(stream, new Size(256, 256))) { IconSource = "embedded fallback"; return (Icon)source.Clone(); }
        } catch { }
        return null;
    }

    internal static string ReadNotices(Stream stream, bool compressed) {
        if (stream == null) return null;
        if (compressed) using (var gzip = new GZipStream(stream, CompressionMode.Decompress, true)) return ReadBoundedNotice(gzip);
        return ReadBoundedNotice(stream);
    }

    static string ReadBoundedNotice(Stream stream) {
        const int limit = 262144;
        using (var output = new MemoryStream()) {
            var buffer = new byte[4096];
            int read;
            while ((read = stream.Read(buffer, 0, Math.Min(buffer.Length, limit + 1 - (int)output.Length))) > 0) {
                output.Write(buffer, 0, read);
                if (output.Length > limit) throw new InvalidDataException("License text exceeds size limit.");
            }
            return new UTF8Encoding(false, true).GetString(output.ToArray()).TrimStart('\ufeff');
        }
    }

    public static string Notices() {
        foreach (string name in new[] { "third-party-notices.gz", "third-party-notices.txt" }) try {
            using (var stream = Assembly.GetExecutingAssembly().GetManifestResourceStream(name)) {
                if (stream != null && stream.Length <= 262144) {
                    string text = ReadNotices(stream, name.EndsWith(".gz", StringComparison.Ordinal));
                    if (!String.IsNullOrEmpty(text)) return text;
                }
            }
        } catch { }
        return "本安装器包含清漆层多版本统一组件（含笔刷优化与 V-HSV）。";
    }
}
