using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;
using System.IO.Compression;
using System.Text;

public sealed class SetupBrand {
    public string Brand, ProductName, Version, IconResource;
    public string IconSource { get; private set; }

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
            IconResource = Value("IconResource", "")
        };
    }

    static string Value(string name, string fallback) {
        var field = typeof(PackageIdentity).GetField(name, BindingFlags.Public | BindingFlags.Static);
        string value = field == null ? null : field.GetValue(null) as string;
        return String.IsNullOrWhiteSpace(value) ? fallback : value;
    }

    // L04: 100% original programmatic geometric app badge drawn in code (zero external .ico files).
    static Icon CreateProgrammaticIcon(int size) {
        using (var bmp = new Bitmap(size, size, System.Drawing.Imaging.PixelFormat.Format32bppArgb))
        using (var g = Graphics.FromImage(bmp)) {
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.PixelOffsetMode = PixelOffsetMode.HighQuality;
            g.Clear(Color.Transparent);

            float pad = size * 0.06f;
            float side = size - pad * 2f;
            float rad = side * 0.24f;
            using (var bgPath = new GraphicsPath()) {
                float d = rad * 2f;
                bgPath.AddArc(pad, pad, d, d, 180, 90);
                bgPath.AddArc(pad + side - d, pad, d, d, 270, 90);
                bgPath.AddArc(pad + side - d, pad + side - d, d, d, 0, 90);
                bgPath.AddArc(pad, pad + side - d, d, d, 90, 90);
                bgPath.CloseFigure();
                using (var br = new LinearGradientBrush(
                    new RectangleF(pad, pad, side, side),
                    Color.FromArgb(46, 52, 62), Color.FromArgb(28, 32, 39), 45f)) {
                    g.FillPath(br, bgPath);
                }
                using (var pen = new Pen(Color.FromArgb(90, 145, 220, 255), Math.Max(1.5f, size * 0.025f))) {
                    g.DrawPath(pen, bgPath);
                }
            }

            // Geometric open 'C' arc in accent blue
            float arcPad = size * 0.22f;
            float arcSide = size - arcPad * 2f;
            using (var arcPen = new Pen(Color.FromArgb(46, 154, 255), Math.Max(3f, size * 0.115f))) {
                arcPen.StartCap = LineCap.Round;
                arcPen.EndCap = LineCap.Round;
                g.DrawArc(arcPen, arcPad, arcPad, arcSide, arcSide, 42f, 276f);
            }

            // Minimal '+' emblem on the right
            float cx = size * 0.65f;
            float cy = size * 0.50f;
            float arm = size * 0.125f;
            using (var plusPen = new Pen(Color.FromArgb(236, 244, 255), Math.Max(2.5f, size * 0.085f))) {
                plusPen.StartCap = LineCap.Round;
                plusPen.EndCap = LineCap.Round;
                g.DrawLine(plusPen, cx - arm, cy, cx + arm, cy);
                g.DrawLine(plusPen, cx, cy - arm, cx, cy + arm);
            }

            IntPtr hIcon = bmp.GetHicon();
            try {
                using (var tmp = Icon.FromHandle(hIcon))
                    return (Icon)tmp.Clone();
            } finally {
                DestroyIcon(hIcon);
            }
        }
    }

    public Icon LoadIcon() {
        try {
            Icon icon = CreateProgrammaticIcon(64);
            IconSource = "programmatic vector";
            return icon;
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
