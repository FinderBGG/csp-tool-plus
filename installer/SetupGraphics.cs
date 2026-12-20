using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
using System.Windows.Forms;

public enum SetupIcon {
    None,
    Close,
    Minimize,
    Moon,
    Sun,
    Folder,
    Search,
    ChevronDown,
    Check,
    Reset,
    Wrench,
    Info,
    External,
    Shield,
    MenuLines,
    Globe,
    Refresh
}

public static class SetupGraphics {
    [DllImport("uxtheme.dll", CharSet = CharSet.Unicode), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    static extern int SetWindowTheme(IntPtr hwnd, string pszSubAppName, string pszSubIdList);

    public static void ApplyDarkScrollBar(Control control, bool dark) {
        if (control == null || !control.IsHandleCreated) return;
        try { SetWindowTheme(control.Handle, dark ? "DarkMode_Explorer" : "Explorer", null); } catch { }
    }
    public static GraphicsPath RoundedRect(RectangleF bounds, float radius) {
        var path = new GraphicsPath();
        if (bounds.Width <= 0f || bounds.Height <= 0f) return path;
        float r = Math.Max(0f, Math.Min(radius, Math.Min(bounds.Width, bounds.Height) * 0.5f));
        if (r < 0.5f) {
            path.AddRectangle(bounds);
            path.CloseFigure();
            return path;
        }
        float d = r * 2f;
        path.AddArc(bounds.X, bounds.Y, d, d, 180f, 90f);
        path.AddArc(bounds.Right - d, bounds.Y, d, d, 270f, 90f);
        path.AddArc(bounds.Right - d, bounds.Bottom - d, d, d, 0f, 90f);
        path.AddArc(bounds.X, bounds.Bottom - d, d, d, 90f, 90f);
        path.CloseFigure();
        return path;
    }

    public static GraphicsPath RoundedTopRect(RectangleF bounds, float radius) {
        var path = new GraphicsPath();
        if (bounds.Width <= 0f || bounds.Height <= 0f) return path;
        float r = Math.Max(0f, Math.Min(radius, Math.Min(bounds.Width * 0.5f, bounds.Height)));
        if (r < 0.5f) {
            path.AddRectangle(bounds);
            path.CloseFigure();
            return path;
        }
        float d = r * 2f;
        path.AddArc(bounds.X, bounds.Y, d, d, 180f, 90f);
        path.AddArc(bounds.Right - d, bounds.Y, d, d, 270f, 90f);
        path.AddLine(bounds.Right, bounds.Bottom, bounds.X, bounds.Bottom);
        path.CloseFigure();
        return path;
    }

    public static void SetHighQuality(Graphics g) {
        g.SmoothingMode = SmoothingMode.AntiAlias;
        g.PixelOffsetMode = PixelOffsetMode.HighQuality;
        g.InterpolationMode = InterpolationMode.HighQualityBicubic;
    }

    public static void FillRounded(Graphics g, Color color, RectangleF bounds, float radius) {
        SetHighQuality(g);
        using (var path = RoundedRect(bounds, radius))
        using (var brush = new SolidBrush(color))
            g.FillPath(brush, path);
    }

    public static void DrawRounded(Graphics g, Color color, float strokeWidth, RectangleF bounds, float radius) {
        SetHighQuality(g);
        using (var path = RoundedRect(bounds, radius))
        using (var pen = new Pen(color, strokeWidth))
            g.DrawPath(pen, path);
    }

    public static void DrawIcon(Graphics g, SetupIcon icon, RectangleF box, Color color, float dpiScale) {
        if (icon == SetupIcon.None || box.Width <= 2f || box.Height <= 2f) return;
        SetHighQuality(g);
        float stroke = Math.Max(1.25f, 1.45f * dpiScale);
        float cx = box.X + box.Width * 0.5f;
        float cy = box.Y + box.Height * 0.5f;
        float s = Math.Min(box.Width, box.Height);
        float half = s * 0.5f;

        using (var pen = new Pen(color, stroke)) {
            pen.StartCap = LineCap.Round;
            pen.EndCap = LineCap.Round;
            pen.LineJoin = LineJoin.Round;

            switch (icon) {
                case SetupIcon.Close: {
                    float d = s * 0.30f;
                    g.DrawLine(pen, cx - d, cy - d, cx + d, cy + d);
                    g.DrawLine(pen, cx + d, cy - d, cx - d, cy + d);
                    break;
                }
                case SetupIcon.Minimize: {
                    float d = s * 0.32f;
                    g.DrawLine(pen, cx - d, cy, cx + d, cy);
                    break;
                }
                case SetupIcon.Moon: {
                    // Clean geometric crescent moon (two intersecting circles) matching CSP 5.x settings sheet
                    float r = s * 0.40f;
                    // Outer arc from ~-40 deg counter-clockwise? In GDI+, 0=right, 90=down, 270=up.
                    // Points at 32 deg (lower-right) and 282 deg (upper-top) form a graceful left-facing crescent.
                    using (var path = new GraphicsPath()) {
                        path.AddArc(cx - r, cy - r, r * 2f, r * 2f, 28f, 252f); // from 28° clockwise through 90°,180°,270° to 280°
                        // Inner concave curve back from 280° to 28° using a smooth Bezier approximating the bite circle
                        float xTop = cx + r * (float)Math.Cos(280.0 * Math.PI / 180.0);
                        float yTop = cy + r * (float)Math.Sin(280.0 * Math.PI / 180.0);
                        float xBot = cx + r * (float)Math.Cos(28.0 * Math.PI / 180.0);
                        float yBot = cy + r * (float)Math.Sin(28.0 * Math.PI / 180.0);
                        float c1x = cx - r * 0.16f, c1y = cy - r * 0.22f;
                        float c2x = cx + r * 0.10f, c2y = cy + r * 0.44f;
                        path.AddBezier(xTop, yTop, c1x, c1y, c2x, c2y, xBot, yBot);
                        path.CloseFigure();
                        g.DrawPath(pen, path);
                    }
                    break;
                }
                case SetupIcon.Sun: {
                    float r = s * 0.21f;
                    g.DrawEllipse(pen, cx - r, cy - r, r * 2f, r * 2f);
                    float r1 = s * 0.32f, r2 = s * 0.43f;
                    for (int i = 0; i < 8; i++) {
                        double a = i * Math.PI / 4.0;
                        float dx = (float)Math.Cos(a), dy = (float)Math.Sin(a);
                        g.DrawLine(pen, cx + dx * r1, cy + dy * r1, cx + dx * r2, cy + dy * r2);
                    }
                    break;
                }
                case SetupIcon.Folder: {
                    float x0 = cx - half * 0.80f, y0 = cy - half * 0.56f;
                    float w = half * 1.60f, h = half * 1.16f;
                    float tabW = w * 0.42f, tabH = h * 0.22f;
                    using (var path = new GraphicsPath()) {
                        path.AddLine(x0, y0 + tabH, x0, y0);
                        path.AddLine(x0, y0, x0 + tabW, y0);
                        path.AddLine(x0 + tabW, y0, x0 + tabW + tabH, y0 + tabH);
                        path.AddLine(x0 + tabW + tabH, y0 + tabH, x0 + w, y0 + tabH);
                        path.AddLine(x0 + w, y0 + tabH, x0 + w, y0 + h);
                        path.AddLine(x0 + w, y0 + h, x0, y0 + h);
                        path.CloseFigure();
                        g.DrawPath(pen, path);
                    }
                    break;
                }
                case SetupIcon.Search: {
                    float r = s * 0.27f;
                    float ox = cx - s * 0.08f, oy = cy - s * 0.08f;
                    g.DrawEllipse(pen, ox - r, oy - r, r * 2f, r * 2f);
                    float start = r * 0.72f;
                    g.DrawLine(pen, ox + start, oy + start, cx + s * 0.36f, cy + s * 0.36f);
                    break;
                }
                case SetupIcon.ChevronDown: {
                    float dx = s * 0.28f, dy = s * 0.14f;
                    g.DrawLine(pen, cx - dx, cy - dy, cx, cy + dy);
                    g.DrawLine(pen, cx, cy + dy, cx + dx, cy - dy);
                    break;
                }
                case SetupIcon.Check: {
                    g.DrawLine(pen, cx - s * 0.30f, cy + s * 0.02f, cx - s * 0.06f, cy + s * 0.26f);
                    g.DrawLine(pen, cx - s * 0.06f, cy + s * 0.26f, cx + s * 0.34f, cy - s * 0.24f);
                    break;
                }
                case SetupIcon.Reset: {
                    // Counter-clockwise arc with arrowhead (matching Filter Gallery reset icon)
                    float r = s * 0.34f;
                    g.DrawArc(pen, cx - r, cy - r, r * 2f, r * 2f, -45f, 295f);
                    float ax = cx - r * 0.78f, ay = cy - r * 0.56f;
                    g.DrawLine(pen, ax, ay, ax - s * 0.14f, ay - s * 0.02f);
                    g.DrawLine(pen, ax, ay, ax + s * 0.02f, ay - s * 0.16f);
                    break;
                }
                case SetupIcon.Wrench: {
                    // Diagnostic sliders / tool icon (clean horizontal tracks + nodes)
                    float xL = cx - s * 0.36f, xR = cx + s * 0.36f;
                    float y1 = cy - s * 0.24f, y2 = cy, y3 = cy + s * 0.24f;
                    float nr = s * 0.09f;
                    g.DrawLine(pen, xL, y1, cx - s * 0.12f, y1);
                    g.DrawEllipse(pen, cx - s * 0.12f, y1 - nr, nr * 2f, nr * 2f);
                    g.DrawLine(pen, cx - s * 0.12f + nr * 2f, y1, xR, y1);

                    g.DrawLine(pen, xL, y2, cx + s * 0.06f, y2);
                    g.DrawEllipse(pen, cx + s * 0.06f, y2 - nr, nr * 2f, nr * 2f);
                    g.DrawLine(pen, cx + s * 0.06f + nr * 2f, y2, xR, y2);

                    g.DrawLine(pen, xL, y3, cx - s * 0.20f, y3);
                    g.DrawEllipse(pen, cx - s * 0.20f, y3 - nr, nr * 2f, nr * 2f);
                    g.DrawLine(pen, cx - s * 0.20f + nr * 2f, y3, xR, y3);
                    break;
                }
                case SetupIcon.Info: {
                    float r = s * 0.38f;
                    g.DrawEllipse(pen, cx - r, cy - r, r * 2f, r * 2f);
                    g.DrawLine(pen, cx, cy - s * 0.02f, cx, cy + s * 0.20f);
                    using (var dot = new SolidBrush(color)) {
                        float dr = Math.Max(1.2f, stroke * 0.72f);
                        g.FillEllipse(dot, cx - dr, cy - s * 0.20f - dr, dr * 2f, dr * 2f);
                    }
                    break;
                }
                case SetupIcon.External: {
                    float x0 = cx - s * 0.32f, y0 = cy - s * 0.32f, w = s * 0.64f;
                    g.DrawLine(pen, x0 + w * 0.45f, y0, x0, y0);
                    g.DrawLine(pen, x0, y0, x0, y0 + w);
                    g.DrawLine(pen, x0, y0 + w, x0 + w, y0 + w);
                    g.DrawLine(pen, x0 + w, y0 + w, x0 + w, y0 + w * 0.55f);
                    g.DrawLine(pen, cx - s * 0.04f, cy + s * 0.04f, x0 + w, y0);
                    g.DrawLine(pen, x0 + w * 0.62f, y0, x0 + w, y0);
                    g.DrawLine(pen, x0 + w, y0, x0 + w, y0 + w * 0.38f);
                    break;
                }
                case SetupIcon.Shield: {
                    using (var path = new GraphicsPath()) {
                        path.AddLine(cx, cy - s * 0.40f, cx + s * 0.32f, cy - s * 0.26f);
                        path.AddLine(cx + s * 0.32f, cy - s * 0.26f, cx + s * 0.28f, cy + s * 0.06f);
                        path.AddLine(cx + s * 0.28f, cy + s * 0.06f, cx, cy + s * 0.40f);
                        path.AddLine(cx, cy + s * 0.40f, cx - s * 0.28f, cy + s * 0.06f);
                        path.AddLine(cx - s * 0.28f, cy + s * 0.06f, cx - s * 0.32f, cy - s * 0.26f);
                        path.CloseFigure();
                        g.DrawPath(pen, path);
                    }
                    break;
                }
                case SetupIcon.MenuLines: {
                    float dx = s * 0.34f, dy = s * 0.22f;
                    g.DrawLine(pen, cx - dx, cy - dy, cx + dx, cy - dy);
                    g.DrawLine(pen, cx - dx, cy, cx + dx, cy);
                    g.DrawLine(pen, cx - dx, cy + dy, cx + dx, cy + dy);
                    break;
                }
                case SetupIcon.Globe: {
                    float r = s * 0.39f;
                    g.DrawEllipse(pen, cx - r, cy - r, r * 2f, r * 2f);
                    g.DrawLine(pen, cx - r, cy, cx + r, cy);
                    float rx = r * 0.48f;
                    g.DrawEllipse(pen, cx - rx, cy - r, rx * 2f, r * 2f);
                    break;
                }
                case SetupIcon.Refresh: {
                    float r = s * 0.34f;
                    g.DrawArc(pen, cx - r, cy - r, r * 2f, r * 2f, 45f, 290f);
                    float ax = cx + r * 0.78f, ay = cy - r * 0.56f;
                    g.DrawLine(pen, ax, ay, ax + s * 0.02f, ay - s * 0.16f);
                    g.DrawLine(pen, ax, ay, ax - s * 0.15f, ay - s * 0.01f);
                    break;
                }
            }
        }
    }
}

// Per-pixel 32-bit RGBA anti-aliased outer rounded frame + soft drop shadow
// so Win10 & Win11 both render silky-smooth non-Win32 rounded corners with zero stair-stepping.
public sealed class RoundedShadowFrame : NativeWindow, IDisposable {
    const int WS_POPUP = unchecked((int)0x80000000);
    const int WS_EX_LAYERED = 0x00080000;
    const int WS_EX_TRANSPARENT = 0x00000020;
    const int WS_EX_TOOLWINDOW = 0x00000080;
    const int WS_EX_NOACTIVATE = 0x08000000;
    const uint SWP_NOACTIVATE = 0x0010;
    const uint SWP_SHOWWINDOW = 0x0040;
    const uint SWP_HIDEWINDOW = 0x0080;
    const uint SWP_NOSIZE = 0x0001;
    const byte AC_SRC_OVER = 0x00;
    const byte AC_SRC_ALPHA = 0x01;
    const int ULW_ALPHA = 0x02;

    [StructLayout(LayoutKind.Sequential)]
    struct POINT { public int x, y; }

    [StructLayout(LayoutKind.Sequential)]
    struct SIZE { public int cx, cy; }

    [StructLayout(LayoutKind.Sequential, Pack = 1)]
    struct BLENDFUNCTION {
        public byte BlendOp, BlendFlags, SourceConstantAlpha, AlphaFormat;
    }

    [DllImport("user32.dll", SetLastError = true)]
    static extern bool UpdateLayeredWindow(IntPtr hwnd, IntPtr hdcDst, ref POINT pptDst, ref SIZE psize,
        IntPtr hdcSrc, ref POINT pptSrc, int crKey, ref BLENDFUNCTION pblend, int dwFlags);

    [DllImport("user32.dll")] static extern IntPtr GetDC(IntPtr hWnd);
    [DllImport("user32.dll")] static extern int ReleaseDC(IntPtr hWnd, IntPtr hDC);
    [DllImport("gdi32.dll")] static extern IntPtr CreateCompatibleDC(IntPtr hDC);
    [DllImport("gdi32.dll")] static extern bool DeleteDC(IntPtr hdc);
    [DllImport("gdi32.dll")] static extern IntPtr SelectObject(IntPtr hDC, IntPtr hObject);
    [DllImport("gdi32.dll")] static extern bool DeleteObject(IntPtr hObject);
    [DllImport("user32.dll")] static extern bool SetWindowPos(IntPtr hWnd, IntPtr hWndInsertAfter, int X, int Y, int cx, int cy, uint uFlags);
    [DllImport("user32.dll")] static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);

    readonly Form owner;
    int shadowPad = 16;
    Size lastRenderedOwnerSize;
    int lastRadius;
    int lastHeaderHeight;
    Color lastBg, lastHeaderBg, lastBorder;
    bool lastActive;
    bool disposed;

    public RoundedShadowFrame(Form ownerForm) {
        owner = ownerForm;
    }

    void EnsureCreated() {
        if (disposed || Handle != IntPtr.Zero || owner == null || !owner.IsHandleCreated) return;
        var cp = new CreateParams {
            Caption = "",
            Style = WS_POPUP,
            ExStyle = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            X = owner.Left - shadowPad,
            Y = owner.Top - shadowPad,
            Width = Math.Max(1, owner.Width + shadowPad * 2),
            Height = Math.Max(1, owner.Height + shadowPad * 2)
        };
        CreateHandle(cp);
    }

    public void SyncPosition(bool visible) {
        if (disposed || owner == null || !owner.IsHandleCreated) return;
        if (!visible || !owner.Visible || owner.WindowState == FormWindowState.Minimized) {
            if (Handle != IntPtr.Zero) ShowWindow(Handle, 0);
            return;
        }
        EnsureCreated();
        if (Handle == IntPtr.Zero) return;
        SetWindowPos(Handle, owner.Handle, owner.Left - shadowPad, owner.Top - shadowPad,
            owner.Width + shadowPad * 2, owner.Height + shadowPad * 2, SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOSIZE);
    }

    public void Render(int radius, int headerHeight, Color bg, Color headerBg, Color border, bool active, int dpi) {
        if (disposed || owner == null || !owner.IsHandleCreated) return;
        if (!owner.Visible || owner.WindowState == FormWindowState.Minimized) {
            if (Handle != IntPtr.Zero) ShowWindow(Handle, 0);
            return;
        }
        int pad = DpiSupport.Scale(18, dpi);
        shadowPad = pad;
        EnsureCreated();
        if (Handle == IntPtr.Zero) return;

        Size ow = owner.Size;
        if (ow.Width <= 4 || ow.Height <= 4) return;

        bool needRedraw = ow != lastRenderedOwnerSize || radius != lastRadius || headerHeight != lastHeaderHeight ||
            bg != lastBg || headerBg != lastHeaderBg || border != lastBorder || active != lastActive;
        if (!needRedraw) {
            SyncPosition(true);
            return;
        }

        lastRenderedOwnerSize = ow;
        lastRadius = radius;
        lastHeaderHeight = headerHeight;
        lastBg = bg;
        lastHeaderBg = headerBg;
        lastBorder = border;
        lastActive = active;

        int bmpW = ow.Width + pad * 2;
        int bmpH = ow.Height + pad * 2;
        int dropY = DpiSupport.Scale(4, dpi);

        using (var bmp = new Bitmap(bmpW, bmpH, PixelFormat.Format32bppPArgb)) {
            using (var g = Graphics.FromImage(bmp)) {
                SetupGraphics.SetHighQuality(g);
                g.Clear(Color.Transparent);

                // Multi-ring soft Gaussian-approximated drop shadow matching CSP 5.x modal sheet
                int rings = Math.Max(8, pad - 2);
                int maxAlpha = active ? 20 : 11;
                for (int i = rings; i >= 1; i--) {
                    float t = (float)i / rings;
                    int a = (int)Math.Round(maxAlpha * (1f - t) * (1f - t) * 1.15f);
                    if (a <= 0) continue;
                    float spread = i * 0.92f;
                    var sr = new RectangleF(pad - spread, pad + dropY * (0.35f + 0.65f * t) - spread * 0.72f,
                        ow.Width + spread * 2f, ow.Height + spread * 1.85f);
                    using (var sp = SetupGraphics.RoundedRect(sr, radius + spread * 0.75f))
                    using (var sb = new SolidBrush(Color.FromArgb(a, 0, 0, 0)))
                        g.FillPath(sb, sp);
                }

                // Anti-aliased outer rounded window sheet (seamlessly backs the 1px-inset clipped Form)
                var bodyRect = new RectangleF(pad, pad, ow.Width, ow.Height);
                using (var bodyPath = SetupGraphics.RoundedRect(bodyRect, radius))
                using (var bodyBrush = new SolidBrush(bg))
                    g.FillPath(bodyBrush, bodyPath);

                // Anti-aliased top rounded title bar strip
                if (headerHeight > 0 && headerBg != bg) {
                    var hdrRect = new RectangleF(pad, pad, ow.Width, Math.Min(ow.Height, headerHeight + 1));
                    using (var hdrPath = SetupGraphics.RoundedTopRect(hdrRect, radius))
                    using (var hdrBrush = new SolidBrush(headerBg))
                        g.FillPath(hdrBrush, hdrPath);
                }

                // Subtle anti-aliased outer rim stroke
                var borderRect = new RectangleF(pad + 0.5f, pad + 0.5f, ow.Width - 1f, ow.Height - 1f);
                using (var borderPath = SetupGraphics.RoundedRect(borderRect, Math.Max(1f, radius - 0.5f)))
                using (var borderPen = new Pen(border, Math.Max(1f, dpi / 96f)))
                    g.DrawPath(borderPen, borderPath);
            }

            IntPtr screenDc = GetDC(IntPtr.Zero);
            IntPtr memDc = CreateCompatibleDC(screenDc);
            IntPtr hBitmap = IntPtr.Zero;
            IntPtr oldBitmap = IntPtr.Zero;
            try {
                hBitmap = bmp.GetHbitmap(Color.FromArgb(0));
                oldBitmap = SelectObject(memDc, hBitmap);
                var ptDst = new POINT { x = owner.Left - pad, y = owner.Top - pad };
                var sz = new SIZE { cx = bmpW, cy = bmpH };
                var ptSrc = new POINT { x = 0, y = 0 };
                var blend = new BLENDFUNCTION {
                    BlendOp = AC_SRC_OVER,
                    BlendFlags = 0,
                    SourceConstantAlpha = 255,
                    AlphaFormat = AC_SRC_ALPHA
                };
                UpdateLayeredWindow(Handle, screenDc, ref ptDst, ref sz, memDc, ref ptSrc, 0, ref blend, ULW_ALPHA);
                SetWindowPos(Handle, owner.Handle, ptDst.x, ptDst.y, bmpW, bmpH, SWP_NOACTIVATE | SWP_SHOWWINDOW);
            } finally {
                if (oldBitmap != IntPtr.Zero) SelectObject(memDc, oldBitmap);
                if (hBitmap != IntPtr.Zero) DeleteObject(hBitmap);
                DeleteDC(memDc);
                ReleaseDC(IntPtr.Zero, screenDc);
            }
        }
    }

    public void Dispose() {
        if (disposed) return;
        disposed = true;
        if (Handle != IntPtr.Zero) DestroyHandle();
    }
}
