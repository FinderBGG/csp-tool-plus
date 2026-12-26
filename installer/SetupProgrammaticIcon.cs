using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;

// L04: Brand app icon renderer backed by the repository's embedded transparent PNG asset
// (assets/branding/csp-tool-plus-icon.png -> resource "brand-icon.png"), with programmatic fallback.
// Shared by SetupBrand (runtime window/header icon) and build_unified.py (build-time /win32icon).
public static class SetupProgrammaticIcon {
    [DllImport("user32.dll"), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    static extern bool DestroyIcon(IntPtr icon);

    public const string BrandPngResourceName = "brand-icon.png";

    static byte[] TryReadEmbeddedBrandPngBytes() {
        try {
            using (var stream = Assembly.GetExecutingAssembly().GetManifestResourceStream(BrandPngResourceName)) {
                if (stream == null || stream.Length < 64 || stream.Length > 4 * 1024 * 1024) return null;
                using (var ms = new MemoryStream((int)stream.Length)) {
                    stream.CopyTo(ms);
                    return ms.ToArray();
                }
            }
        } catch {
            return null;
        }
    }

    public static bool HasEmbeddedBrandPng() {
        return TryReadEmbeddedBrandPngBytes() != null;
    }

    public static Bitmap RenderBitmap(int size) {
        byte[] pngBytes = TryReadEmbeddedBrandPngBytes();
        if (pngBytes != null) {
            using (var ms = new MemoryStream(pngBytes))
            using (var src = new Bitmap(ms)) {
                var bmp = new Bitmap(size, size, PixelFormat.Format32bppArgb);
                using (var g = Graphics.FromImage(bmp)) {
                    g.SmoothingMode = SmoothingMode.HighQuality;
                    g.PixelOffsetMode = PixelOffsetMode.HighQuality;
                    g.InterpolationMode = InterpolationMode.HighQualityBicubic;
                    g.CompositingQuality = CompositingQuality.HighQuality;
                    g.Clear(Color.Transparent);
                    using (var ia = new ImageAttributes()) {
                        ia.SetWrapMode(WrapMode.TileFlipXY);
                        g.DrawImage(src, new Rectangle(0, 0, size, size), 0, 0, src.Width, src.Height, GraphicsUnit.Pixel, ia);
                    }
                }
                return bmp;
            }
        }
        return RenderProgrammaticFallback(size);
    }

    static Bitmap RenderProgrammaticFallback(int size) {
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

    public static readonly int[] StandardIcoSizes = new[] { 16, 20, 24, 32, 40, 48, 64, 96, 128, 256 };

    static byte[] EncodeDib32Frame(Bitmap bmp) {
        int w = bmp.Width;
        int h = bmp.Height;
        int xorStride = w * 4;
        int xorBytes = xorStride * h;
        int andStride = ((w + 31) / 32) * 4;
        int andBytes = andStride * h;

        var rect = new Rectangle(0, 0, w, h);
        var data = bmp.LockBits(rect, ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
        byte[] topDown = new byte[data.Stride * h];
        try {
            Marshal.Copy(data.Scan0, topDown, 0, topDown.Length);
        } finally {
            bmp.UnlockBits(data);
        }

        using (var ms = new MemoryStream(40 + xorBytes + andBytes))
        using (var bw = new BinaryWriter(ms)) {
            // BITMAPINFOHEADER (40 bytes) — standard uncompressed 32-bpp BGRA icon DIB
            bw.Write((uint)40);                  // biSize
            bw.Write((int)w);                    // biWidth
            bw.Write((int)(h * 2));              // biHeight (XOR + AND masks combined)
            bw.Write((ushort)1);                 // biPlanes
            bw.Write((ushort)32);                // biBitCount
            bw.Write((uint)0);                   // biCompression (BI_RGB)
            bw.Write((uint)(xorBytes + andBytes)); // biSizeImage
            bw.Write((int)0);                    // biXPelsPerMeter
            bw.Write((int)0);                    // biYPelsPerMeter
            bw.Write((uint)0);                   // biClrUsed
            bw.Write((uint)0);                   // biClrImportant

            byte[] xorRow = new byte[xorStride];
            byte[] andBuf = new byte[andBytes];
            for (int y = h - 1; y >= 0; y--) {
                int srcRow = y * data.Stride;
                int andRowOff = (h - 1 - y) * andStride;
                for (int x = 0; x < w; x++) {
                    int sp = srcRow + x * 4;
                    byte b = topDown[sp + 0];
                    byte g = topDown[sp + 1];
                    byte r = topDown[sp + 2];
                    byte a = topDown[sp + 3];
                    int dp = x * 4;
                    if (a == 0) {
                        xorRow[dp + 0] = 0;
                        xorRow[dp + 1] = 0;
                        xorRow[dp + 2] = 0;
                        xorRow[dp + 3] = 0;
                        andBuf[andRowOff + (x >> 3)] |= (byte)(0x80 >> (x & 7));
                    } else {
                        xorRow[dp + 0] = b;
                        xorRow[dp + 1] = g;
                        xorRow[dp + 2] = r;
                        xorRow[dp + 3] = a;
                    }
                }
                bw.Write(xorRow);
            }
            bw.Write(andBuf);
            bw.Flush();
            return ms.ToArray();
        }
    }

    public static byte[] BuildMultiSizeIcoBytes() {
        int[] sizes = StandardIcoSizes;
        var frames = new List<byte[]>(sizes.Length);
        for (int i = 0; i < sizes.Length; i++) {
            using (var bmp = RenderBitmap(sizes[i])) {
                if (sizes[i] >= 256) {
                    // Per Microsoft Windows Icon spec, only 256x256 is PNG-compressed;
                    // all smaller sizes (16..128) use uncompressed 32-bpp DIB + 1-bpp AND mask
                    // for universal Windows Explorer / Shell icon cache compatibility.
                    using (var ms = new MemoryStream()) {
                        bmp.Save(ms, ImageFormat.Png);
                        frames.Add(ms.ToArray());
                    }
                } else {
                    frames.Add(EncodeDib32Frame(bmp));
                }
            }
        }

        using (var ms = new MemoryStream())
        using (var bw = new BinaryWriter(ms)) {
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
            bw.Flush();
            return ms.ToArray();
        }
    }

    public static void WriteMultiSizeIco(string outputPath) {
        string dir = Path.GetDirectoryName(outputPath);
        if (!String.IsNullOrEmpty(dir)) Directory.CreateDirectory(dir);
        File.WriteAllBytes(outputPath, BuildMultiSizeIcoBytes());
    }
}
