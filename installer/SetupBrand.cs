using System;
using System.Drawing;
using System.IO;
using System.Reflection;
using System.IO.Compression;
using System.Text;

public sealed class SetupBrand {
    public string Brand, ProductName, Version, IconResource;
    public string IconSource { get; private set; }

    public static SetupBrand Current() {
        string brand = Value("Brand", "UNIFIED");
        if (brand != "CSP" && brand != "UDM") brand = "UNIFIED";
        string defaultProduct = "CSP Tool PLUS";
        return new SetupBrand {
            Brand = brand,
            ProductName = Value("ProductName", defaultProduct),
            Version = Value("Version", PackageIdentity.Release),
            IconResource = Value("IconResource", "")
        };
    }

    static string Value(string name, string fallback) {
        var field = typeof(PackageIdentity).GetField(name, BindingFlags.Public | BindingFlags.Static);
        string value = field == null ? null : field.GetValue(null) as string;
        return String.IsNullOrWhiteSpace(value) ? fallback : value;
    }

    public Icon LoadIcon() {
        try {
            Icon icon = SetupProgrammaticIcon.CreateIcon(64);
            IconSource = SetupProgrammaticIcon.HasEmbeddedBrandPng() ? "embedded brand png" : "programmatic vector";
            return icon;
        } catch {
            return null;
        }
    }

    public Bitmap LoadLogoBitmap(int size = 128) {
        try {
            return SetupProgrammaticIcon.RenderBitmap(size);
        } catch {
            return null;
        }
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
        return Notices(SetupLang.Current);
    }

    public static string Notices(AppLanguage lang) {
        string[] names = lang == AppLanguage.En
            ? new[] { "third-party-notices-en.gz", "third-party-notices-en.txt", "third-party-notices.gz", "third-party-notices.txt" }
            : new[] { "third-party-notices.gz", "third-party-notices.txt" };
        foreach (string name in names) try {
            using (var stream = Assembly.GetExecutingAssembly().GetManifestResourceStream(name)) {
                if (stream != null && stream.Length <= 262144) {
                    string text = ReadNotices(stream, name.EndsWith(".gz", StringComparison.Ordinal));
                    if (!String.IsNullOrEmpty(text)) return text;
                }
            }
        } catch { }
        return lang == AppLanguage.En
            ? "This installer bundles the unified CSP Tool PLUS components (including brush optimization, smooth filters, and V-HSV)."
            : "本安装器包含清漆层多版本统一组件（含笔刷优化、平滑滤镜与 V-HSV）。";
    }
}
