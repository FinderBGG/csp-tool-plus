using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.IO;
using System.Runtime.InteropServices;

// L04: 100% original programmatic geometric app badge drawn in code (zero external .ico assets).
// Shared by SetupBrand (runtime window/header icon) and build_unified.py (build-time /win32icon).
public static class SetupProgrammaticIcon {
    [DllImport("user32.dll"), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    static extern bool DestroyIcon(IntPtr icon);

    public static Bitmap RenderBitmap(int size) {
        var bmp = new Bitmap(size, size, PixelFormat.Format32bppArgb);
        using (var g = Graphics.FromImage(bmp)) {
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.PixelOffsetMode = PixelOffsetMode.HighQuality;
            g.InterpolationMode = InterpolationMode.HighQualityBicubic;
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
                using (var pen = new Pen(Color.FromArgb(90, 145, 220, 255), Math.Max(1.0f, size * 0.025f))) {
                    g.DrawPath(pen, bgPath);
                }
            }

            // Geometric open 'C' arc in accent blue
            float arcPad = size * 0.22f;
            float arcSide = size - arcPad * 2f;
            using (var arcPen = new Pen(Color.FromArgb(46, 154, 255), Math.Max(2.0f, size * 0.115f))) {
                arcPen.StartCap = LineCap.Round;
                arcPen.EndCap = LineCap.Round;
                g.DrawArc(arcPen, arcPad, arcPad, arcSide, arcSide, 42f, 276f);
            }

            // Minimal '+' emblem on the right
            float cx = size * 0.65f;
            float cy = size * 0.50f;
            float arm = size * 0.125f;
            using (var plusPen = new Pen(Color.FromArgb(236, 244, 255), Math.Max(1.6f, size * 0.085f))) {
                plusPen.StartCap = LineCap.Round;
                plusPen.EndCap = LineCap.Round;
                g.DrawLine(plusPen, cx - arm, cy, cx + arm, cy);
                g.DrawLine(plusPen, cx, cy - arm, cx, cy + arm);
            }
        }
        return bmp;
    }

    public static Icon CreateIcon(int size) {
        using (var bmp = RenderBitmap(size)) {
            IntPtr hIcon = bmp.GetHicon();
            try {
                using (var tmp = Icon.FromHandle(hIcon))
                    return (Icon)tmp.Clone();
            } finally {
                DestroyIcon(hIcon);
            }
        }
    }

    public static void WriteMultiSizeIco(string outputPath) {
        int[] sizes = new[] { 16, 24, 32, 48, 64, 256 };
        var frames = new List<byte[]>(sizes.Length);
        for (int i = 0; i < sizes.Length; i++) {
            using (var bmp = RenderBitmap(sizes[i]))
            using (var ms = new MemoryStream()) {
                bmp.Save(ms, ImageFormat.Png);
                frames.Add(ms.ToArray());
            }
        }

        string dir = Path.GetDirectoryName(outputPath);
        if (!String.IsNullOrEmpty(dir)) Directory.CreateDirectory(dir);

        using (var fs = new FileStream(outputPath, FileMode.Create, FileAccess.Write, FileShare.None))
        using (var bw = new BinaryWriter(fs)) {
            // ICONDIR header (6 bytes)
            bw.Write((ushort)0);
            bw.Write((ushort)1);
            bw.Write((ushort)sizes.Length);

            int offset = 6 + sizes.Length * 16;
            for (int i = 0; i < sizes.Length; i++) {
                byte dim = sizes[i] >= 256 ? (byte)0 : (byte)sizes[i];
                bw.Write(dim);              // bWidth
                bw.Write(dim);              // bHeight
                bw.Write((byte)0);          // bColorCount
                bw.Write((byte)0);          // bReserved
                bw.Write((ushort)1);        // wPlanes
                bw.Write((ushort)32);       // wBitCount
                bw.Write(frames[i].Length); // dwBytesInRes
                bw.Write(offset);           // dwImageOffset
                offset += frames[i].Length;
            }
            for (int i = 0; i < frames.Count; i++) {
                bw.Write(frames[i]);
            }
        }
    }
}
