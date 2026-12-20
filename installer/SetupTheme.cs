using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Windows.Forms;

public static class DpiSupport {
    [DllImport("user32.dll", SetLastError = true), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    static extern bool SetProcessDpiAwarenessContext(IntPtr dpiContext);

    [DllImport("shcore.dll"), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    static extern int SetProcessDpiAwareness(int awareness);

    [DllImport("user32.dll", SetLastError = true), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    static extern bool SetProcessDPIAware();

    [DllImport("user32.dll"), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    static extern uint GetDpiForWindow(IntPtr hwnd);

    [DllImport("user32.dll"), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    static extern uint GetDpiForSystem();

    public static void EnablePerMonitorV2() {
        try {
            if (SetProcessDpiAwarenessContext(new IntPtr(-4))) return;
        } catch { }
        try {
            if (SetProcessDpiAwareness(2) == 0) return;
        } catch { }
        try { SetProcessDPIAware(); } catch { }
    }

    public static int GetWindowDpi(IntPtr hwnd) {
        if (hwnd != IntPtr.Zero) {
            try {
                uint d = GetDpiForWindow(hwnd);
                if (d >= 72 && d <= 576) return (int)d;
            } catch { }
        }
        try {
            uint d = GetDpiForSystem();
            if (d >= 72 && d <= 576) return (int)d;
        } catch { }
        try {
            using (var g = Graphics.FromHwnd(IntPtr.Zero)) {
                int d = (int)Math.Round(g.DpiY);
                if (d >= 72 && d <= 576) return d;
            }
        } catch { }
        return 96;
    }

    public static Font CreatePixelFont(FontFamily family, float pointsAt96, int dpi, FontStyle style = FontStyle.Regular) {
        float px = Math.Max(8f, pointsAt96 * dpi / 72f);
        try { return new Font(family, px, style, GraphicsUnit.Pixel); }
        catch { return new Font(SystemFonts.MessageBoxFont.FontFamily, px, style, GraphicsUnit.Pixel); }
    }

    public static int Scale(int px96, int dpi) {
        if (px96 == 0) return 0;
        int scaled = (int)Math.Round(px96 * (dpi / 96.0));
        return px96 > 0 ? Math.Max(1, scaled) : Math.Min(-1, scaled);
    }

    public static string StripMnemonic(string text) {
        if (String.IsNullOrEmpty(text)) return "";
        var sb = new System.Text.StringBuilder(text.Length);
        for (int i = 0; i < text.Length; i++) {
            if (text[i] == '&') {
                if (i + 1 < text.Length && text[i + 1] == '&') { sb.Append('&'); i++; }
                continue;
            }
            sb.Append(text[i]);
        }
        return sb.ToString();
    }

    public static Size MeasureSingleLine(string text, Font font, bool stripMnemonic = false) {
        string sample = stripMnemonic ? StripMnemonic(text) : (text ?? "");
        if (sample.Length == 0) sample = "Ag";
        return TextRenderer.MeasureText(sample, font, new Size(int.MaxValue, int.MaxValue),
            TextFormatFlags.NoPadding | TextFormatFlags.SingleLine);
    }

    public static Size MeasureWrapped(string text, Font font, int maxWidth) {
        string sample = String.IsNullOrEmpty(text) ? "Ag" : text;
        int w = Math.Max(32, maxWidth);
        return TextRenderer.MeasureText(sample, font, new Size(w, int.MaxValue),
            TextFormatFlags.WordBreak | TextFormatFlags.TextBoxControl | TextFormatFlags.NoPrefix);
    }
}

public sealed class SetupPalette {
    public Color Window;           // #212121 sheet base
    public Color Caption;          // #282828 rounded header bar
    public Color Content;          // #424242 elevated rounded card & popup menu
    public Color CardHover;        // #4E4E4E hover surface inside card/popup
    public Color Control;          // #525252 capsule input / dropdown trigger
    public Color ControlHover;     // #5F5F5F hovered capsule control
    public Color Secondary;        // #606060 secondary full-pill button
    public Color SecondaryHover;   // #757575 hovered secondary pill
    public Color SecondaryPressed; // #505050 pressed secondary pill
    public Color Chip;             // #383838 compact chip / badge
    public Color LogSurface;       // #2B2B2B recessed log area well
    public Color Divider;          // #333333 1px internal row hairline
    public Color DockDivider;      // #4A4A4A bottom vertical divider
    public Color Border;           // #3E3E3E active outer rounded hairline
    public Color BorderInactive;   // #2E2E2E inactive outer rounded hairline
    public Color Text;             // #FFFFFF primary crisp text
    public Color TextBody;         // #E0E0E0 secondary readable body text
    public Color Muted;            // #9F9F9F muted hints & inactive icons
    public Color Accent;           // #2196F3 Material Blue 500
    public Color AccentHover;      // #42A5F5
    public Color AccentPressed;    // #1976D2
    public Color AccentText;       // #FFFFFF text on Accent fill
    public Color AccentSoft;       // translucent accent tint
    public Color Danger;           // #EF5350
    public Color DangerSoft;       // translucent danger tint
    public Color TrackBg;          // #525252 slider/progress track
    public Color TrackFg;          // #FFFFFF active progress pill
    public Color ToggleOffTrack;   // #9F9F9F off toggle track
    public Color ToggleKnob;       // #212121 dark knob inside toggle
    public string Source;

    public bool IsDark { get { return Window.GetBrightness() < 0.5f; } }

    public static SetupPalette ModernDark(string source = "CSP 5.x filter gallery dark") {
        return new SetupPalette {
            Window = Color.FromArgb(0x21, 0x21, 0x21),
            Caption = Color.FromArgb(0x28, 0x28, 0x28),
            Content = Color.FromArgb(0x42, 0x42, 0x42),
            CardHover = Color.FromArgb(0x4E, 0x4E, 0x4E),
            Control = Color.FromArgb(0x52, 0x52, 0x52),
            ControlHover = Color.FromArgb(0x60, 0x60, 0x60),
            Secondary = Color.FromArgb(0x60, 0x60, 0x60),
            SecondaryHover = Color.FromArgb(0x75, 0x75, 0x75),
            SecondaryPressed = Color.FromArgb(0x50, 0x50, 0x50),
            Chip = Color.FromArgb(0x38, 0x38, 0x38),
            LogSurface = Color.FromArgb(0x2B, 0x2B, 0x2B),
            Divider = Color.FromArgb(0x33, 0x33, 0x33),
            DockDivider = Color.FromArgb(0x4A, 0x4A, 0x4A),
            Border = Color.FromArgb(0x3E, 0x3E, 0x3E),
            BorderInactive = Color.FromArgb(0x2E, 0x2E, 0x2E),
            Text = Color.FromArgb(0xFF, 0xFF, 0xFF),
            TextBody = Color.FromArgb(0xE0, 0xE0, 0xE0),
            Muted = Color.FromArgb(0x9F, 0x9F, 0x9F),
            Accent = Color.FromArgb(0x21, 0x96, 0xF3),
            AccentHover = Color.FromArgb(0x42, 0xA5, 0xF5),
            AccentPressed = Color.FromArgb(0x19, 0x76, 0xD2),
            AccentText = Color.FromArgb(0xFF, 0xFF, 0xFF),
            AccentSoft = Color.FromArgb(46, 0x21, 0x96, 0xF3),
            Danger = Color.FromArgb(0xEF, 0x53, 0x50),
            DangerSoft = Color.FromArgb(46, 0xEF, 0x53, 0x50),
            TrackBg = Color.FromArgb(0x52, 0x52, 0x52),
            TrackFg = Color.FromArgb(0xFF, 0xFF, 0xFF),
            ToggleOffTrack = Color.FromArgb(0x9F, 0x9F, 0x9F),
            ToggleKnob = Color.FromArgb(0x21, 0x21, 0x21),
            Source = source
        };
    }

    public static SetupPalette ModernLight(string source = "CSP 5.x filter gallery light") {
        return new SetupPalette {
            Window = Color.FromArgb(0xF2, 0xF2, 0xF2),
            Caption = Color.FromArgb(0xE9, 0xE9, 0xE9),
            Content = Color.FromArgb(0xFF, 0xFF, 0xFF),
            CardHover = Color.FromArgb(0xF3, 0xF6, 0xFA),
            Control = Color.FromArgb(0xEB, 0xEB, 0xEB),
            ControlHover = Color.FromArgb(0xDF, 0xDF, 0xDF),
            Secondary = Color.FromArgb(0xD8, 0xD8, 0xD8),
            SecondaryHover = Color.FromArgb(0xC8, 0xC8, 0xC8),
            SecondaryPressed = Color.FromArgb(0xBA, 0xBA, 0xBA),
            Chip = Color.FromArgb(0xEB, 0xEB, 0xEB),
            LogSurface = Color.FromArgb(0xF7, 0xF7, 0xF7),
            Divider = Color.FromArgb(0xE5, 0xE5, 0xE5),
            DockDivider = Color.FromArgb(0xD0, 0xD0, 0xD0),
            Border = Color.FromArgb(0xC8, 0xC8, 0xC8),
            BorderInactive = Color.FromArgb(0xDA, 0xDA, 0xDA),
            Text = Color.FromArgb(0x1E, 0x1E, 0x1E),
            TextBody = Color.FromArgb(0x2E, 0x2E, 0x2E),
            Muted = Color.FromArgb(0x6E, 0x6E, 0x6E),
            Accent = Color.FromArgb(0x21, 0x96, 0xF3),
            AccentHover = Color.FromArgb(0x1E, 0x88, 0xE5),
            AccentPressed = Color.FromArgb(0x15, 0x65, 0xC0),
            AccentText = Color.FromArgb(0xFF, 0xFF, 0xFF),
            AccentSoft = Color.FromArgb(30, 0x21, 0x96, 0xF3),
            Danger = Color.FromArgb(0xD3, 0x2F, 0x2F),
            DangerSoft = Color.FromArgb(26, 0xD3, 0x2F, 0x2F),
            TrackBg = Color.FromArgb(0xD8, 0xD8, 0xD8),
            TrackFg = Color.FromArgb(0x21, 0x96, 0xF3),
            ToggleOffTrack = Color.FromArgb(0xBD, 0xBD, 0xBD),
            ToggleKnob = Color.FromArgb(0xFF, 0xFF, 0xFF),
            Source = source
        };
    }

    public static SetupPalette Default() { return ModernDark(); }

    public static SetupPalette Load(string brand) {
        try {
            var type = typeof(SetupPalette).Assembly.GetType("SetupHostTheme");
            var method = type == null ? null : type.GetMethod("Load", BindingFlags.Public | BindingFlags.Static);
            var loaded = method == null ? null : method.Invoke(null, new object[] { brand }) as SetupPalette;
            if (loaded != null) return loaded;
        } catch { }
        return Default();
    }
}

public enum SetupButtonVariant {
    PrimaryPill,
    SecondaryPill,
    ChipPill,
    GhostTool,
    CaptionCircle
}

public sealed class SetupButton : Button {
    public SetupPalette Palette;
    public SetupButtonVariant Variant = SetupButtonVariant.SecondaryPill;
    public SetupIcon VectorIcon = SetupIcon.None;
    public bool DangerAccent;
    public Color? ExplicitBacking;
    bool hot, pressed;
    int currentDpi = 96;

    public bool Primary {
        get { return Variant == SetupButtonVariant.PrimaryPill; }
        set { if (value) Variant = SetupButtonVariant.PrimaryPill; else if (Variant == SetupButtonVariant.PrimaryPill) Variant = SetupButtonVariant.SecondaryPill; }
    }

    public bool CaptionButton {
        get { return Variant == SetupButtonVariant.CaptionCircle; }
        set { if (value) Variant = SetupButtonVariant.CaptionCircle; }
    }

    public SetupButton(SetupPalette palette) {
        Palette = palette;
        FlatStyle = FlatStyle.Flat;
        FlatAppearance.BorderSize = 0;
        UseVisualStyleBackColor = false;
        Cursor = Cursors.Hand;
        SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.SupportsTransparentBackColor, true);
    }

    public void UpdateDpi(int dpi, Font font) {
        if (currentDpi == dpi && ReferenceEquals(Font, font)) return;
        currentDpi = dpi;
        Font = font;
        Invalidate();
    }

    public void SetPalette(SetupPalette palette) {
        Palette = palette;
        Invalidate();
    }

    public Size MeasureIdealSize(int dpi, int minWidth96, int minHeight96) {
        currentDpi = dpi;
        if (Variant == SetupButtonVariant.CaptionCircle) {
            int sz = DpiSupport.Scale(Math.Max(28, minWidth96), dpi);
            return new Size(sz, sz);
        }
        var textSize = String.IsNullOrEmpty(Text) ? Size.Empty : DpiSupport.MeasureSingleLine(Text, Font, true);
        int iconW = VectorIcon != SetupIcon.None ? DpiSupport.Scale(14, dpi) : 0;
        int iconGap = (VectorIcon != SetupIcon.None && !String.IsNullOrEmpty(Text)) ? DpiSupport.Scale(6, dpi) : 0;
        int padX = Variant == SetupButtonVariant.GhostTool ? DpiSupport.Scale(10, dpi)
                 : Variant == SetupButtonVariant.ChipPill ? DpiSupport.Scale(13, dpi)
                 : DpiSupport.Scale(20, dpi);
        int padY = Variant == SetupButtonVariant.GhostTool ? DpiSupport.Scale(6, dpi)
                 : Variant == SetupButtonVariant.ChipPill ? DpiSupport.Scale(5, dpi)
                 : DpiSupport.Scale(8, dpi);
        int w = Math.Max(DpiSupport.Scale(minWidth96, dpi), iconW + iconGap + textSize.Width + padX * 2);
        int h = Math.Max(DpiSupport.Scale(minHeight96, dpi), Math.Max(iconW, textSize.Height) + padY * 2);
        return new Size(w, h);
    }

    protected override void OnMouseEnter(EventArgs e) { hot = true; Invalidate(); base.OnMouseEnter(e); }
    protected override void OnMouseLeave(EventArgs e) { hot = false; pressed = false; Invalidate(); base.OnMouseLeave(e); }
    protected override void OnMouseDown(MouseEventArgs e) { if (e.Button == MouseButtons.Left) { pressed = true; Invalidate(); } base.OnMouseDown(e); }
    protected override void OnMouseUp(MouseEventArgs e) { pressed = false; Invalidate(); base.OnMouseUp(e); }

    Color ResolveBacking() {
        if (ExplicitBacking.HasValue) return ExplicitBacking.Value;
        if (Variant == SetupButtonVariant.CaptionCircle) return Palette.Caption;
        if (Parent != null) return Parent.BackColor;
        return Palette.Window;
    }

    protected override void OnPaint(PaintEventArgs e) {
        var g = e.Graphics;
        var p = Palette;
        float dpiScale = currentDpi / 96f;
        using (var bg = new SolidBrush(ResolveBacking()))
            g.FillRectangle(bg, ClientRectangle);

        var rect = new RectangleF(0.5f, 0.5f, Math.Max(1f, Width - 1f), Math.Max(1f, Height - 1f));
        float radius = rect.Height * 0.5f;

        Color fill = Color.Transparent;
        Color fg = Enabled ? p.Text : p.Muted;

        switch (Variant) {
            case SetupButtonVariant.PrimaryPill:
                fill = !Enabled ? p.Chip : pressed ? p.AccentPressed : hot ? p.AccentHover : p.Accent;
                fg = Enabled ? p.AccentText : p.Muted;
                break;
            case SetupButtonVariant.SecondaryPill:
                fill = !Enabled ? p.Chip : pressed ? p.SecondaryPressed : hot ? p.SecondaryHover : p.Secondary;
                fg = Enabled ? p.Text : p.Muted;
                break;
            case SetupButtonVariant.ChipPill:
                fill = !Enabled ? p.Chip : pressed ? p.SecondaryPressed : hot ? p.ControlHover : p.Control;
                fg = Enabled ? p.TextBody : p.Muted;
                break;
            case SetupButtonVariant.GhostTool:
                fill = !Enabled ? Color.Transparent : pressed ? p.Control : hot ? p.Chip : Color.Transparent;
                fg = !Enabled ? p.Muted : (DangerAccent && hot) ? p.Danger : p.TextBody;
                break;
            case SetupButtonVariant.CaptionCircle:
                if (Enabled && (hot || pressed)) {
                    fill = pressed ? p.Control : p.Chip;
                }
                fg = !Enabled ? p.Muted : (DangerAccent && hot) ? p.Danger : hot ? p.Text : p.Muted;
                break;
        }

        if (fill.A > 0) {
            if (Variant == SetupButtonVariant.CaptionCircle) {
                float d = Math.Min(rect.Width, rect.Height) - DpiSupport.Scale(2, currentDpi);
                var cr = new RectangleF((Width - d) * 0.5f, (Height - d) * 0.5f, d, d);
                SetupGraphics.FillRounded(g, fill, cr, d * 0.5f);
            } else {
                SetupGraphics.FillRounded(g, fill, rect, radius);
            }
        }

        if (Variant == SetupButtonVariant.CaptionCircle && VectorIcon != SetupIcon.None) {
            float ic = DpiSupport.Scale(12, currentDpi);
            SetupGraphics.DrawIcon(g, VectorIcon, new RectangleF((Width - ic) * 0.5f, (Height - ic) * 0.5f, ic, ic), fg, dpiScale);
        } else {
            string cleanText = Text ?? "";
            var textSize = String.IsNullOrEmpty(cleanText) ? Size.Empty : DpiSupport.MeasureSingleLine(cleanText, Font, true);
            int iconPx = VectorIcon != SetupIcon.None ? DpiSupport.Scale(14, currentDpi) : 0;
            int iconGap = (VectorIcon != SetupIcon.None && !String.IsNullOrEmpty(cleanText)) ? DpiSupport.Scale(6, currentDpi) : 0;
            int contentW = iconPx + iconGap + textSize.Width;
            int startX = Math.Max(DpiSupport.Scale(4, currentDpi), (Width - contentW) / 2);

            if (VectorIcon != SetupIcon.None) {
                var ib = new RectangleF(startX, (Height - iconPx) * 0.5f, iconPx, iconPx);
                SetupGraphics.DrawIcon(g, VectorIcon, ib, fg, dpiScale);
            }
            if (!String.IsNullOrEmpty(cleanText)) {
                var tr = new Rectangle(startX + iconPx + iconGap, 0, Math.Max(1, Width - (startX + iconPx + iconGap) - DpiSupport.Scale(4, currentDpi)), Height);
                TextRenderer.DrawText(g, cleanText, Font, tr, fg,
                    TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine |
                    (ShowKeyboardCues ? 0 : TextFormatFlags.HidePrefix));
            }
        }

        if (Focused && ShowFocusCues && Enabled && Variant != SetupButtonVariant.CaptionCircle) {
            var fr = new RectangleF(rect.X + 1.5f, rect.Y + 1.5f, Math.Max(1f, rect.Width - 3f), Math.Max(1f, rect.Height - 3f));
            SetupGraphics.DrawRounded(g, p.Accent, Math.Max(1.25f, dpiScale), fr, fr.Height * 0.5f);
        }
    }
}

// CSP 5.x Settings-sheet exact capsule toggle switch (Moon/Sun icon + blue/gray capsule track + round knob)
public sealed class SetupToggleSwitch : Control {
    SetupPalette palette;
    bool isChecked;
    bool hot;
    int currentDpi = 96;

    public event EventHandler CheckedChanged;

    public bool Checked {
        get { return isChecked; }
        set {
            if (isChecked == value) return;
            isChecked = value;
            Invalidate();
            var h = CheckedChanged;
            if (h != null) h(this, EventArgs.Empty);
        }
    }

    public SetupToggleSwitch(SetupPalette p, bool initialChecked) {
        palette = p;
        isChecked = initialChecked;
        TabStop = true;
        Cursor = Cursors.Hand;
        AccessibleName = SetupLang.T("深色模式切换", "Toggle dark mode");
        SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.Selectable, true);
    }

    public void SetPalette(SetupPalette p) {
        palette = p;
        Invalidate();
    }

    public Size MeasureIdealSize(int dpi) {
        currentDpi = dpi;
        int iconSz = DpiSupport.Scale(15, dpi);
        int gap = DpiSupport.Scale(8, dpi);
        int trackW = DpiSupport.Scale(40, dpi);
        int trackH = DpiSupport.Scale(22, dpi);
        return new Size(iconSz + gap + trackW + DpiSupport.Scale(4, dpi), Math.Max(iconSz, trackH) + DpiSupport.Scale(4, dpi));
    }

    protected override void OnMouseEnter(EventArgs e) { hot = true; Invalidate(); base.OnMouseEnter(e); }
    protected override void OnMouseLeave(EventArgs e) { hot = false; Invalidate(); base.OnMouseLeave(e); }
    protected override void OnClick(EventArgs e) { Checked = !Checked; base.OnClick(e); }
    protected override void OnKeyDown(KeyEventArgs e) {
        if (e.KeyCode == Keys.Space || e.KeyCode == Keys.Enter) { Checked = !Checked; e.Handled = true; }
        base.OnKeyDown(e);
    }

    protected override void OnPaint(PaintEventArgs e) {
        var g = e.Graphics;
        float dpiScale = currentDpi / 96f;
        using (var bg = new SolidBrush(Parent != null ? Parent.BackColor : palette.Window))
            g.FillRectangle(bg, ClientRectangle);

        int iconSz = DpiSupport.Scale(15, currentDpi);
        int gap = DpiSupport.Scale(8, currentDpi);
        int trackW = DpiSupport.Scale(40, currentDpi);
        int trackH = DpiSupport.Scale(22, currentDpi);
        int x0 = DpiSupport.Scale(2, currentDpi);
        int iy = (Height - iconSz) / 2;

        Color iconCol = hot ? palette.Text : palette.TextBody;
        SetupGraphics.DrawIcon(g, isChecked ? SetupIcon.Moon : SetupIcon.Sun, new RectangleF(x0, iy, iconSz, iconSz), iconCol, dpiScale);

        int tx = x0 + iconSz + gap;
        int ty = (Height - trackH) / 2;
        var trackRect = new RectangleF(tx, ty, trackW, trackH);
        Color trackCol = isChecked ? (hot ? palette.AccentHover : palette.Accent) : palette.ToggleOffTrack;
        SetupGraphics.FillRounded(g, trackCol, trackRect, trackH * 0.5f);

        float pad = Math.Max(2f, DpiSupport.Scale(2, currentDpi));
        float knobD = trackH - pad * 2f;
        float kx = isChecked ? (trackRect.Right - pad - knobD) : (trackRect.X + pad);
        SetupGraphics.FillRounded(g, palette.ToggleKnob, new RectangleF(kx, trackRect.Y + pad, knobD, knobD), knobD * 0.5f);
    }
}

public enum SupportBadgeState {
    Neutral,
    Supported,
    Unsupported,
    Busy
}

// Compact Filter-Gallery pill badge for host support status (never leaks version lists)
public sealed class SetupStatusPill : Control {
    SetupPalette palette;
    SupportBadgeState badgeState = SupportBadgeState.Neutral;
    int currentDpi = 96;

    public SetupStatusPill(SetupPalette p) {
        palette = p;
        Text = SetupLang.StatusPending;
        SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer, true);
    }

    public void SetState(SupportBadgeState state, string text) {
        badgeState = state;
        Text = text ?? "";
        Invalidate();
    }

    public void SetPalette(SetupPalette p) { palette = p; Invalidate(); }

    public void UpdateDpi(int dpi, Font font) {
        if (currentDpi == dpi && ReferenceEquals(Font, font)) return;
        currentDpi = dpi;
        Font = font;
        Invalidate();
    }

    public Size MeasureIdealSize(int dpi) {
        currentDpi = dpi;
        var sz = DpiSupport.MeasureSingleLine(Text, Font);
        int dotSpace = DpiSupport.Scale(12, dpi);
        int padX = DpiSupport.Scale(10, dpi);
        int padY = DpiSupport.Scale(4, dpi);
        return new Size(dotSpace + sz.Width + padX * 2, Math.Max(DpiSupport.Scale(22, dpi), sz.Height + padY * 2));
    }

    protected override void OnPaint(PaintEventArgs e) {
        var g = e.Graphics;
        using (var bg = new SolidBrush(Parent != null ? Parent.BackColor : palette.Content))
            g.FillRectangle(bg, ClientRectangle);

        var rect = new RectangleF(0.5f, 0.5f, Math.Max(1f, Width - 1f), Math.Max(1f, Height - 1f));
        Color fill, border, dotCol, textCol;
        if (badgeState == SupportBadgeState.Supported) {
            fill = palette.AccentSoft;
            border = palette.Accent;
            dotCol = palette.Accent;
            textCol = palette.IsDark ? Color.FromArgb(0x90, 0xCA, 0xF9) : palette.AccentPressed;
        } else if (badgeState == SupportBadgeState.Unsupported) {
            fill = palette.DangerSoft;
            border = palette.Danger;
            dotCol = palette.Danger;
            textCol = palette.IsDark ? Color.FromArgb(0xFF, 0xAB, 0xA8) : palette.Danger;
        } else {
            fill = palette.Chip;
            border = Color.Transparent;
            dotCol = badgeState == SupportBadgeState.Busy ? palette.Accent : palette.Muted;
            textCol = palette.Muted;
        }

        SetupGraphics.FillRounded(g, fill, rect, rect.Height * 0.5f);
        if (border.A > 0) SetupGraphics.DrawRounded(g, border, Math.Max(1f, currentDpi / 96f), rect, rect.Height * 0.5f);

        float dotD = DpiSupport.Scale(6, currentDpi);
        float padL = DpiSupport.Scale(9, currentDpi);
        SetupGraphics.FillRounded(g, dotCol, new RectangleF(padL, (Height - dotD) * 0.5f, dotD, dotD), dotD * 0.5f);

        int tx = (int)Math.Ceiling(padL + dotD + DpiSupport.Scale(6, currentDpi));
        var tr = new Rectangle(tx, 0, Math.Max(1, Width - tx - DpiSupport.Scale(6, currentDpi)), Height);
        TextRenderer.DrawText(g, Text, Font, tr, textCol,
            TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.NoPrefix | TextFormatFlags.EndEllipsis);
    }
}

// Smooth full-pill indeterminate progress indicator modeled on CSP 5.x floating slider bar (Image 3)
public sealed class SetupPillProgress : Control {
    SetupPalette palette;
    readonly Timer animTimer = new Timer();
    float phase;
    bool running;

    public SetupPillProgress(SetupPalette p) {
        palette = p;
        animTimer.Interval = 28;
        animTimer.Tick += (s, e) => {
            phase += 0.032f;
            if (phase > 1.4f) phase = -0.4f;
            Invalidate();
        };
        SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer, true);
    }

    public bool Running {
        get { return running; }
        set {
            running = value;
            if (running) { phase = -0.35f; animTimer.Start(); }
            else { animTimer.Stop(); }
            Invalidate();
        }
    }

    public void SetPalette(SetupPalette p) { palette = p; Invalidate(); }

    protected override void OnPaint(PaintEventArgs e) {
        var g = e.Graphics;
        using (var bg = new SolidBrush(Parent != null ? Parent.BackColor : palette.Content))
            g.FillRectangle(bg, ClientRectangle);
        if (Width <= 4 || Height <= 2) return;

        var track = new RectangleF(0.5f, 0.5f, Width - 1f, Height - 1f);
        float r = track.Height * 0.5f;
        SetupGraphics.FillRounded(g, palette.TrackBg, track, r);

        if (running) {
            float segW = Math.Max(track.Height * 2f, track.Width * 0.34f);
            float x0 = Math.Max(track.X, track.X + phase * track.Width);
            float x1 = Math.Min(track.Right, track.X + phase * track.Width + segW);
            if (x1 - x0 > 2f) {
                var seg = new RectangleF(x0, track.Y, x1 - x0, track.Height);
                SetupGraphics.FillRounded(g, palette.Accent, seg, r);
            }
        }
    }

    protected override void Dispose(bool disposing) {
        if (disposing) animTimer.Dispose();
        base.Dispose(disposing);
    }
}

// CSP 5.x Filter-Gallery full-pill path selector + floating #424242 rounded menu (#2196F3 text + ✓ active state)
public sealed class SetupPathBox : Control {
    public SetupPalette Palette;
    public readonly List<string> Items = new List<string>();
    readonly TextBox editor = new TextBox();
    readonly ToolStripDropDown popup = new ToolStripDropDown();
    readonly PopupListPanel popupPanel;
    int selectedIndex = -1;
    int currentDpi = 96;
    bool hover, focused;
    int itemHeight = 26;

    public event EventHandler SelectedIndexChanged;

    public int ItemHeight { get { return itemHeight; } }

    public int SelectedIndex {
        get { return selectedIndex; }
        set {
            if (value >= 0 && value < Items.Count) {
                selectedIndex = value;
                if (editor.Text != Items[value]) editor.Text = Items[value];
            } else {
                selectedIndex = -1;
            }
            Invalidate();
            var h = SelectedIndexChanged;
            if (h != null) h(this, EventArgs.Empty);
        }
    }

    public override string Text {
        get { return editor.Text; }
        set {
            string v = value ?? "";
            editor.Text = v;
            selectedIndex = FindExactIndex(v);
            Invalidate();
        }
    }

    public SetupPathBox(SetupPalette p) {
        Palette = p;
        SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer, true);
        editor.BorderStyle = BorderStyle.None;
        editor.BackColor = p.Control;
        editor.ForeColor = p.Text;
        editor.GotFocus += (s, e) => { focused = true; Invalidate(); };
        editor.LostFocus += (s, e) => { focused = false; Invalidate(); };
        editor.TextChanged += (s, e) => {
            selectedIndex = FindExactIndex(editor.Text);
            OnTextChanged(EventArgs.Empty);
        };
        editor.KeyDown += (s, e) => {
            if (e.KeyCode == Keys.Down && Items.Count > 0) {
                ShowPopup();
                e.Handled = true;
            }
        };
        Controls.Add(editor);

        popupPanel = new PopupListPanel(this);
        var host = new ToolStripControlHost(popupPanel) {
            Margin = Padding.Empty,
            Padding = Padding.Empty,
            AutoSize = false
        };
        popup.Padding = Padding.Empty;
        popup.Margin = Padding.Empty;
        popup.AutoSize = false;
        popup.DropShadowEnabled = true;
        popup.Items.Add(host);
    }

    int FindExactIndex(string value) {
        for (int i = 0; i < Items.Count; i++)
            if (String.Equals(Items[i], value, StringComparison.OrdinalIgnoreCase)) return i;
        return -1;
    }

    public void SetPalette(SetupPalette p) {
        Palette = p;
        editor.BackColor = hover ? p.ControlHover : p.Control;
        editor.ForeColor = p.Text;
        Invalidate();
    }

    public void UpdateDpiMetrics(int dpi, Font font) {
        currentDpi = dpi;
        Font = font;
        editor.Font = font;
        var line = DpiSupport.MeasureSingleLine("C:\\Program Files\\路径Ag", font);
        itemHeight = Math.Max(DpiSupport.Scale(22, dpi), line.Height + DpiSupport.Scale(6, dpi));
        LayoutEditor();
        Invalidate();
    }

    public void RefreshDropDownWidth() { /* Popup measures dynamically on open */ }

    protected override void OnResize(EventArgs e) {
        base.OnResize(e);
        LayoutEditor();
    }

    protected override void OnEnabledChanged(EventArgs e) {
        base.OnEnabledChanged(e);
        editor.Enabled = Enabled;
        editor.BackColor = Enabled ? Palette.Control : Palette.Chip;
        editor.ForeColor = Enabled ? Palette.Text : Palette.Muted;
        Invalidate();
    }

    void LayoutEditor() {
        int padL = DpiSupport.Scale(14, currentDpi);
        int chevronZone = DpiSupport.Scale(32, currentDpi);
        int eh = Math.Max(Font.Height + 2, editor.PreferredHeight);
        int ey = Math.Max(2, (Height - eh) / 2);
        editor.SetBounds(padL, ey, Math.Max(24, Width - padL - chevronZone), eh);
    }

    protected override void OnMouseEnter(EventArgs e) {
        hover = true;
        if (Enabled) editor.BackColor = Palette.ControlHover;
        Invalidate();
        base.OnMouseEnter(e);
    }

    protected override void OnMouseLeave(EventArgs e) {
        if (!ClientRectangle.Contains(PointToClient(Cursor.Position))) {
            hover = false;
            if (Enabled) editor.BackColor = Palette.Control;
            Invalidate();
        }
        base.OnMouseLeave(e);
    }

    protected override void OnMouseDown(MouseEventArgs e) {
        base.OnMouseDown(e);
        if (!Enabled || e.Button != MouseButtons.Left) return;
        int chevronZone = DpiSupport.Scale(36, currentDpi);
        if (e.X >= Width - chevronZone && Items.Count > 0) {
            if (popup.Visible) popup.Close();
            else ShowPopup();
        } else {
            editor.Focus();
        }
    }

    public void ShowPopup() {
        if (!Enabled || Items.Count == 0 || !IsHandleCreated) return;
        int rowH = Math.Max(DpiSupport.Scale(34, currentDpi), DpiSupport.MeasureSingleLine("Ag路径", Font).Height + DpiSupport.Scale(14, currentDpi));
        int padV = DpiSupport.Scale(8, currentDpi);
        int padH = DpiSupport.Scale(14, currentDpi);
        int checkW = DpiSupport.Scale(26, currentDpi);
        int maxW = Width;
        foreach (string item in Items) {
            int w = DpiSupport.MeasureSingleLine(item, Font).Width + padH * 2 + checkW;
            if (w > maxW) maxW = w;
        }
        int screenLimit = DpiSupport.Scale(680, currentDpi);
        try {
            var wa = Screen.FromControl(this).WorkingArea;
            if (wa.Width > 200) screenLimit = Math.Min(screenLimit, wa.Width - DpiSupport.Scale(32, currentDpi));
        } catch { }
        int popW = Math.Max(Width, Math.Min(maxW, screenLimit));
        int visibleRows = Math.Min(Items.Count, 7);
        int popH = visibleRows * rowH + padV * 2;

        popupPanel.Configure(popW, popH, rowH, padV, currentDpi);
        popup.Size = new Size(popW, popH);
        popup.BackColor = Palette.Content;
        int r = DpiSupport.Scale(12, currentDpi);
        using (var path = SetupGraphics.RoundedRect(new RectangleF(0, 0, popW, popH), r)) {
            if (popup.Region != null) popup.Region.Dispose();
            popup.Region = new Region(path);
        }
        popup.Show(this, new Point(0, Height + DpiSupport.Scale(4, currentDpi)));
    }

    protected override void OnPaint(PaintEventArgs e) {
        var g = e.Graphics;
        var p = Palette;
        using (var bg = new SolidBrush(Parent != null ? Parent.BackColor : p.Content))
            g.FillRectangle(bg, ClientRectangle);

        var rect = new RectangleF(0.5f, 0.5f, Math.Max(1f, Width - 1f), Math.Max(1f, Height - 1f));
        float r = rect.Height * 0.5f;
        Color fill = !Enabled ? p.Chip : hover ? p.ControlHover : p.Control;
        SetupGraphics.FillRounded(g, fill, rect, r);
        if (focused && Enabled) {
            SetupGraphics.DrawRounded(g, p.Accent, Math.Max(1.4f, 1.5f * currentDpi / 96f), rect, r);
        }

        // Draw Filter Gallery clean chevron on the right
        int chevronZone = DpiSupport.Scale(32, currentDpi);
        float ic = DpiSupport.Scale(12, currentDpi);
        float cx = Width - chevronZone * 0.5f - ic * 0.5f - DpiSupport.Scale(2, currentDpi);
        float cy = (Height - ic) * 0.5f;
        Color chevCol = (!Enabled || Items.Count == 0) ? p.Muted : p.TextBody;
        SetupGraphics.DrawIcon(g, SetupIcon.ChevronDown, new RectangleF(cx, cy, ic, ic), chevCol, currentDpi / 96f);
    }

    protected override void Dispose(bool disposing) {
        if (disposing) popup.Dispose();
        base.Dispose(disposing);
    }

    sealed class PopupListPanel : Control {
        readonly SetupPathBox owner;
        int rowH = 34, padV = 8, dpi = 96, hoverIndex = -1;

        public PopupListPanel(SetupPathBox ownerBox) {
            owner = ownerBox;
            Cursor = Cursors.Hand;
            SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer, true);
        }

        public void Configure(int w, int h, int rh, int pv, int d) {
            rowH = rh; padV = pv; dpi = d; hoverIndex = -1;
            Size = new Size(w, h);
            Font = owner.Font;
            Invalidate();
        }

        protected override void OnMouseMove(MouseEventArgs e) {
            int idx = (e.Y - padV) / Math.Max(1, rowH);
            if (idx < 0 || idx >= owner.Items.Count) idx = -1;
            if (idx != hoverIndex) { hoverIndex = idx; Invalidate(); }
            base.OnMouseMove(e);
        }

        protected override void OnMouseLeave(EventArgs e) {
            hoverIndex = -1; Invalidate(); base.OnMouseLeave(e);
        }

        protected override void OnMouseClick(MouseEventArgs e) {
            int idx = (e.Y - padV) / Math.Max(1, rowH);
            if (idx >= 0 && idx < owner.Items.Count) {
                owner.SelectedIndex = idx;
                owner.popup.Close();
            }
            base.OnMouseClick(e);
        }

        protected override void OnPaint(PaintEventArgs e) {
            var g = e.Graphics;
            var p = owner.Palette;
            float r = DpiSupport.Scale(12, dpi);
            using (var bg = new SolidBrush(p.Content)) g.FillRectangle(bg, ClientRectangle);
            SetupGraphics.DrawRounded(g, p.Border, Math.Max(1f, dpi / 96f),
                new RectangleF(0.5f, 0.5f, Width - 1f, Height - 1f), r);

            int padH = DpiSupport.Scale(12, dpi);
            int checkSz = DpiSupport.Scale(14, dpi);
            int checkRight = DpiSupport.Scale(14, dpi);
            for (int i = 0; i < owner.Items.Count; i++) {
                int y = padV + i * rowH;
                if (y + rowH > Height) break;
                bool sel = i == owner.selectedIndex;
                if (i == hoverIndex) {
                    var hr = new RectangleF(DpiSupport.Scale(6, dpi), y + 1, Width - DpiSupport.Scale(12, dpi), rowH - 2);
                    SetupGraphics.FillRounded(g, p.CardHover, hr, DpiSupport.Scale(7, dpi));
                }
                // Exact Image 4 active style: #2196F3 text + right-aligned #2196F3 checkmark, NO heavy blue bar
                Color tc = sel ? p.Accent : p.TextBody;
                var tr = new Rectangle(padH, y, Math.Max(1, Width - padH - checkRight - checkSz - DpiSupport.Scale(8, dpi)), rowH);
                TextRenderer.DrawText(g, owner.Items[i], Font, tr, tc,
                    TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.PathEllipsis | TextFormatFlags.NoPrefix);
                if (sel) {
                    SetupGraphics.DrawIcon(g, SetupIcon.Check,
                        new RectangleF(Width - checkRight - checkSz, y + (rowH - checkSz) * 0.5f, checkSz, checkSz),
                        p.Accent, dpi / 96f);
                }
            }
        }
    }
}

// CSP 5.x Settings-sheet rounded card (#424242, r=12px, 0px dark border, crisp 1px #333333 internal dividers)
public sealed class SetupGroup : Panel {
    SetupPalette palette;
    int currentDpi = 96;
    readonly List<int> extraDividers = new List<int>();
    Font headerFont;

    public SetupIcon HeaderIcon = SetupIcon.None;
    public Control HeaderRightControl;
    public int CornerRadius { get { return DpiSupport.Scale(12, currentDpi); } }

    public int HeaderTitleRight {
        get {
            int padL = DpiSupport.Scale(14, currentDpi);
            int iconW = HeaderIcon != SetupIcon.None ? (DpiSupport.Scale(15, currentDpi) + DpiSupport.Scale(8, currentDpi)) : 0;
            var hf = headerFont ?? Font;
            return padL + iconW + DpiSupport.MeasureSingleLine(Text, hf).Width;
        }
    }

    public SetupGroup(SetupPalette p, string title, SetupIcon icon = SetupIcon.None) {
        palette = p;
        Text = title;
        HeaderIcon = icon;
        BackColor = p.Content;
        ForeColor = p.Text;
        SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer, true);
    }

    public void SetPalette(SetupPalette p) {
        palette = p;
        BackColor = p.Content;
        ForeColor = p.Text;
        Invalidate();
    }

    public int TitleHeight {
        get {
            if (String.IsNullOrEmpty(Text) && HeaderIcon == SetupIcon.None && HeaderRightControl == null) return 0;
            var f = headerFont ?? Font;
            return Math.Max(DpiSupport.Scale(34, currentDpi), DpiSupport.MeasureSingleLine(Text, f).Height + DpiSupport.Scale(16, currentDpi));
        }
    }

    public int ContentTop {
        get {
            int hdr = TitleHeight;
            return hdr > 0 ? hdr + DpiSupport.Scale(10, currentDpi) : DpiSupport.Scale(12, currentDpi);
        }
    }

    public void SetExtraDividers(params int[] ys) {
        extraDividers.Clear();
        if (ys != null) extraDividers.AddRange(ys);
        Invalidate();
    }

    public void UpdateDpi(int dpi, Font bodyFont, Font titleBoldFont = null) {
        currentDpi = dpi;
        Font = bodyFont;
        headerFont = titleBoldFont ?? bodyFont;
        Invalidate();
    }

    protected override void OnPaint(PaintEventArgs e) {
        var g = e.Graphics;
        using (var outer = new SolidBrush(Parent != null ? Parent.BackColor : palette.Window))
            g.FillRectangle(outer, ClientRectangle);

        var rect = new RectangleF(0.5f, 0.5f, Math.Max(1f, Width - 1f), Math.Max(1f, Height - 1f));
        float r = CornerRadius;
        SetupGraphics.FillRounded(g, palette.Content, rect, r);
        if (!palette.IsDark) {
            SetupGraphics.DrawRounded(g, palette.Divider, Math.Max(1f, currentDpi / 96f), rect, r);
        }

        int hdrH = TitleHeight;
        if (hdrH > 0) {
            int padL = DpiSupport.Scale(14, currentDpi);
            int textX = padL;
            if (HeaderIcon != SetupIcon.None) {
                int ic = DpiSupport.Scale(15, currentDpi);
                SetupGraphics.DrawIcon(g, HeaderIcon, new RectangleF(padL, (hdrH - ic) * 0.5f, ic, ic), palette.TextBody, currentDpi / 96f);
                textX += ic + DpiSupport.Scale(8, currentDpi);
            }
            int rightLimit = HeaderRightControl != null && HeaderRightControl.Visible
                ? Math.Max(textX + 20, HeaderRightControl.Left - DpiSupport.Scale(8, currentDpi))
                : (Width - padL);
            var hf = headerFont ?? Font;
            var tr = new Rectangle(textX, 0, Math.Max(1, rightLimit - textX), hdrH);
            TextRenderer.DrawText(g, Text, hf, tr, palette.Text,
                TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.NoPadding | TextFormatFlags.NoPrefix | TextFormatFlags.EndEllipsis);
        }

        // Internal 1px subtle hairline dividers (exact Image 2 card styling)
        using (var pen = new Pen(palette.Divider, 1f)) {
            if (hdrH > 0) g.DrawLine(pen, 1, hdrH, Width - 2, hdrH);
            foreach (int dy in extraDividers) {
                if (dy > hdrH && dy < Height - 2)
                    g.DrawLine(pen, DpiSupport.Scale(14, currentDpi), dy, Width - DpiSupport.Scale(14, currentDpi), dy);
            }
        }
    }
}

// Custom frameless non-Win32 rounded window with rounded header bar and 32-bit RGBA anti-aliased shadow frame
public class SetupWindow : Form {
    protected SetupPalette Palette;
    protected readonly SetupButton CloseButton;
    protected readonly SetupButton MinimizeButton;
    readonly FontFamily baseFamily;
    readonly float basePointSize;
    Font ownedBodyFont;
    Font ownedHeaderFont;
    Font ownedBadgeFont;
    int ownedFontsDpi = -1;
    RoundedShadowFrame shadowFrame;
    bool active = true;
    int currentDpi = 96;
    bool inDpiChange;
    bool inChromeLayout;
    Size lastRegionSize;
    int lastRegionRadius = -1;
    string captionTitle;

    public bool OperationBusy { get; protected set; }
    public bool ShowAdminBadge { get; protected set; }
    public bool ShowMinimizeButton { get; protected set; }
    public int CurrentDpi { get { return currentDpi; } }
    public int WindowCornerRadius { get { return S(14); } }
    protected int ChromeHeight {
        get {
            var f = ownedHeaderFont ?? Font;
            return Math.Max(S(42), DpiSupport.MeasureSingleLine(captionTitle ?? Text, f).Height + S(18));
        }
    }

#if TEST
    protected Size? TestWorkingAreaOverride;
#endif

    [StructLayout(LayoutKind.Sequential)]
    struct RECT { public int Left, Top, Right, Bottom; }

    [DllImport("user32.dll")] static extern bool ReleaseCapture();
    [DllImport("user32.dll")] static extern IntPtr SendMessage(IntPtr h, int m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] static extern bool SetWindowPos(IntPtr hWnd, IntPtr hWndInsertAfter, int X, int Y, int cx, int cy, uint uFlags);

    public SetupWindow(SetupPalette p, string caption, bool showMinimize = false, bool adminBadge = false) {
        Palette = p;
        captionTitle = caption;
        ShowMinimizeButton = showMinimize;
        ShowAdminBadge = adminBadge;

        AutoScaleMode = AutoScaleMode.None;
        using (var sysFont = (Font)SystemFonts.MessageBoxFont.Clone()) {
            baseFamily = new FontFamily(sysFont.FontFamily.Name);
            basePointSize = Math.Max(9f, Math.Min(10.5f, sysFont.SizeInPoints));
        }
        currentDpi = DpiSupport.GetWindowDpi(IntPtr.Zero);
        ownedBodyFont = DpiSupport.CreatePixelFont(baseFamily, basePointSize, currentDpi);
        ownedHeaderFont = DpiSupport.CreatePixelFont(baseFamily, basePointSize + 0.5f, currentDpi, FontStyle.Bold);
        ownedBadgeFont = DpiSupport.CreatePixelFont(baseFamily, Math.Max(8f, basePointSize - 1.5f), currentDpi, FontStyle.Bold);
        ownedFontsDpi = currentDpi;
        Font = ownedBodyFont;

        BackColor = p.Window;
        ForeColor = p.Text;
        FormBorderStyle = FormBorderStyle.None;
        StartPosition = FormStartPosition.CenterScreen;
        MaximizeBox = false;
        MinimizeBox = showMinimize;
        Text = caption;
        KeyPreview = true;
        DoubleBuffered = true;
        SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);

        MinimizeButton = new SetupButton(p) {
            Text = "",
            Variant = SetupButtonVariant.CaptionCircle,
            VectorIcon = SetupIcon.Minimize,
            TabStop = false,
            AccessibleName = SetupLang.T("最小化", "Minimize"),
            Visible = showMinimize
        };
        MinimizeButton.Click += (s, e) => { if (!OperationBusy) WindowState = FormWindowState.Minimized; };

        CloseButton = new SetupButton(p) {
            Text = "",
            Variant = SetupButtonVariant.CaptionCircle,
            VectorIcon = SetupIcon.Close,
            DangerAccent = true,
            TabStop = false,
            AccessibleName = SetupLang.T("关闭", "Close")
        };
        CloseButton.Click += (s, e) => Close();

        Controls.Add(MinimizeButton);
        Controls.Add(CloseButton);

#if !TEST
        shadowFrame = new RoundedShadowFrame(this);
#endif
    }

    protected int S(int px96) { return DpiSupport.Scale(px96, currentDpi); }

    protected Font MakeFont(float pointSizeAt96, FontStyle style = FontStyle.Regular) {
        return DpiSupport.CreatePixelFont(baseFamily, pointSizeAt96, currentDpi, style);
    }

    protected Size GetWorkingAreaSize() {
#if TEST
        if (TestWorkingAreaOverride.HasValue) return TestWorkingAreaOverride.Value;
#endif
        try {
            var wa = IsHandleCreated ? Screen.FromHandle(Handle).WorkingArea : Screen.PrimaryScreen.WorkingArea;
            if (wa.Width >= 320 && wa.Height >= 240) return wa.Size;
        } catch { }
        return new Size(1920, 1080);
    }

    public void SetCaptionTitle(string title) {
        captionTitle = title ?? "";
        Text = captionTitle;
        Invalidate();
    }

    public void RefreshChromeLanguage() {
        if (MinimizeButton != null) MinimizeButton.AccessibleName = SetupLang.T("最小化", "Minimize");
        if (CloseButton != null) CloseButton.AccessibleName = SetupLang.T("关闭", "Close");
        Invalidate();
    }

    public void SwitchPalette(SetupPalette next) {
        if (next == null) return;
        Palette = next;
        BackColor = next.Window;
        ForeColor = next.Text;
        MinimizeButton.SetPalette(next);
        CloseButton.SetPalette(next);
        OnPaletteChanged();
        UpdateShadowFrame();
        Invalidate(true);
    }

    protected virtual void OnPaletteChanged() { }

    protected void UpdateChromeBounds() {
        if (inChromeLayout || CloseButton == null || MinimizeButton == null) return;
        inChromeLayout = true;
        try {
            int title = ChromeHeight;
            int btnSz = Math.Min(title - S(10), S(28));
            btnSz = Math.Max(S(24), btnSz);
            int topY = (title - btnSz) / 2;
            int rightPad = S(10);
            int gap = S(4);

            CloseButton.UpdateDpi(currentDpi, ownedBodyFont);
            MinimizeButton.UpdateDpi(currentDpi, ownedBodyFont);
            var closeRect = new Rectangle(Math.Max(1, ClientSize.Width - rightPad - btnSz), topY, btnSz, btnSz);
            if (CloseButton.Bounds != closeRect) CloseButton.Bounds = closeRect;
            if (ShowMinimizeButton) {
                if (!MinimizeButton.Visible) MinimizeButton.Visible = true;
                var minRect = new Rectangle(Math.Max(1, closeRect.Left - gap - btnSz), topY, btnSz, btnSz);
                if (MinimizeButton.Bounds != minRect) MinimizeButton.Bounds = minRect;
            } else {
                if (MinimizeButton.Visible) MinimizeButton.Visible = false;
            }
            UpdateRoundedWindowRegion();
            UpdateShadowFrame();
        } finally {
            inChromeLayout = false;
        }
    }

    void UpdateRoundedWindowRegion() {
        if (Width <= 4 || Height <= 4) return;
        int r = WindowCornerRadius;
        if (lastRegionSize.Width == Width && lastRegionSize.Height == Height && lastRegionRadius == r && Region != null) return;
        lastRegionSize = new Size(Width, Height);
        lastRegionRadius = r;
        // Inset by 1px when per-pixel alpha shadow frame is active so the layered frame owns the anti-aliased outer edge
        float inset = shadowFrame != null ? 1f : 0f;
        using (var path = SetupGraphics.RoundedRect(new RectangleF(inset, inset, Math.Max(2f, Width - inset * 2f), Math.Max(2f, Height - inset * 2f)), Math.Max(1f, r - inset))) {
            var old = Region;
            Region = new Region(path);
            if (old != null) old.Dispose();
        }
    }

    void UpdateShadowFrame() {
        if (shadowFrame == null || !IsHandleCreated) return;
        Color borderCol = active ? Palette.Border : Palette.BorderInactive;
        shadowFrame.Render(WindowCornerRadius, ChromeHeight, Palette.Window, Palette.Caption, borderCol, active, currentDpi);
    }

    protected void RebuildDpiFontsAndLayout(int newDpi) {
        newDpi = Math.Max(72, Math.Min(384, newDpi));
        currentDpi = newDpi;
        Font prevBody = null, prevHeader = null, prevBadge = null;
        if (ownedFontsDpi != currentDpi || ownedBodyFont == null) {
            var nextBody = DpiSupport.CreatePixelFont(baseFamily, basePointSize, currentDpi);
            var nextHeader = DpiSupport.CreatePixelFont(baseFamily, basePointSize + 0.5f, currentDpi, FontStyle.Bold);
            var nextBadge = DpiSupport.CreatePixelFont(baseFamily, Math.Max(8f, basePointSize - 1.5f), currentDpi, FontStyle.Bold);

            prevBody = ownedBodyFont;
            prevHeader = ownedHeaderFont;
            prevBadge = ownedBadgeFont;

            ownedBodyFont = nextBody;
            ownedHeaderFont = nextHeader;
            ownedBadgeFont = nextBadge;
            ownedFontsDpi = currentDpi;
            Font = ownedBodyFont;
        }

        ApplyDpiLayout();
        UpdateChromeBounds();

        if (prevBody != null && !ReferenceEquals(prevBody, ownedBodyFont) && !ReferenceEquals(prevBody, Font)) prevBody.Dispose();
        if (prevHeader != null && !ReferenceEquals(prevHeader, ownedHeaderFont)) prevHeader.Dispose();
        if (prevBadge != null && !ReferenceEquals(prevBadge, ownedBadgeFont)) prevBadge.Dispose();
        Invalidate(true);
    }

    protected virtual void ApplyDpiLayout() { }

    protected override void OnHandleCreated(EventArgs e) {
        base.OnHandleCreated(e);
        int actual = DpiSupport.GetWindowDpi(Handle);
        if (actual != currentDpi) RebuildDpiFontsAndLayout(actual);
        else { ApplyDpiLayout(); UpdateChromeBounds(); }
    }

    protected override void OnShown(EventArgs e) {
        base.OnShown(e);
        UpdateRoundedWindowRegion();
        UpdateShadowFrame();
    }

    protected override void OnVisibleChanged(EventArgs e) {
        base.OnVisibleChanged(e);
        if (shadowFrame != null) shadowFrame.SyncPosition(Visible);
    }

    protected override void OnSizeChanged(EventArgs e) {
        base.OnSizeChanged(e);
        UpdateRoundedWindowRegion();
        UpdateShadowFrame();
    }

    protected override void OnLocationChanged(EventArgs e) {
        base.OnLocationChanged(e);
        if (shadowFrame != null) shadowFrame.SyncPosition(Visible);
    }

    protected override void OnMouseDown(MouseEventArgs e) {
        base.OnMouseDown(e);
        if (e.Button == MouseButtons.Left && e.Y <= ChromeHeight) {
            ReleaseCapture();
            SendMessage(Handle, 0xA1, new IntPtr(2), IntPtr.Zero);
        }
    }

    protected override void WndProc(ref Message m) {
        const int WM_DPICHANGED = 0x02E0;
        const int WM_WINDOWPOSCHANGED = 0x0047;
        if (m.Msg == WM_DPICHANGED && !inDpiChange) {
            inDpiChange = true;
            try {
                int newDpi = (int)(m.WParam.ToInt64() & 0xFFFF);
                var suggested = (RECT)Marshal.PtrToStructure(m.LParam, typeof(RECT));
                RebuildDpiFontsAndLayout(newDpi);
                var wa = Screen.FromPoint(new Point(suggested.Left, suggested.Top)).WorkingArea;
                int x = Math.Max(wa.Left, Math.Min(suggested.Left, wa.Right - Width));
                int y = Math.Max(wa.Top, Math.Min(suggested.Top, wa.Bottom - Height));
                SetWindowPos(Handle, IntPtr.Zero, x, y, Width, Height, 0x0004 | 0x0010);
                m.Result = IntPtr.Zero;
                return;
            } finally {
                inDpiChange = false;
            }
        }
        base.WndProc(ref m);
        if (m.Msg == WM_WINDOWPOSCHANGED && shadowFrame != null && Visible) {
            shadowFrame.SyncPosition(true);
        }
    }

    protected override void OnLayout(LayoutEventArgs e) {
        base.OnLayout(e);
        UpdateChromeBounds();
    }

    protected override void OnPaint(PaintEventArgs e) {
        var g = e.Graphics;
        var p = Palette;
        int r = WindowCornerRadius;
        int hdrH = ChromeHeight;

        using (var bg = new SolidBrush(p.Window))
            g.FillRectangle(bg, ClientRectangle);

        // Rounded custom title bar seamlessly hugging the top outer corners
        using (var hdrPath = SetupGraphics.RoundedTopRect(new RectangleF(0, 0, Width, hdrH), r))
        using (var hdrBrush = new SolidBrush(p.Caption)) {
            SetupGraphics.SetHighQuality(g);
            g.FillPath(hdrBrush, hdrPath);
        }

        // Subtle bottom hairline under custom rounded title bar
        using (var div = new Pen(p.Divider, 1f))
            g.DrawLine(div, 0, hdrH, Width, hdrH);

        // Centered bold title + optional Admin capsule badge (CSP 5.x Settings-sheet style)
        string title = captionTitle ?? Text ?? "";
        var hf = ownedHeaderFont ?? Font;
        var titleSz = DpiSupport.MeasureSingleLine(title, hf);
        int badgeW = 0, badgeGap = 0, badgeH = 0;
        string adminBadgeText = SetupLang.AdminBadge;
        if (ShowAdminBadge) {
            var bf = ownedBadgeFont ?? Font;
            var bsz = DpiSupport.MeasureSingleLine(adminBadgeText, bf);
            badgeW = bsz.Width + S(12);
            badgeH = bsz.Height + S(4);
            badgeGap = S(8);
        }
        int totalTitleW = titleSz.Width + badgeGap + badgeW;
        int startX = Math.Max(S(14), (Width - totalTitleW) / 2);
        int maxTitleRight = (ShowMinimizeButton ? MinimizeButton.Left : CloseButton.Left) - S(8);
        int availTitleW = Math.Max(S(40), maxTitleRight - startX - badgeGap - badgeW);
        var titleRect = new Rectangle(startX, 0, Math.Min(titleSz.Width + S(4), availTitleW), hdrH);
        TextRenderer.DrawText(g, title, hf, titleRect, active ? p.Text : p.Muted,
            TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis | TextFormatFlags.NoPrefix);

        if (ShowAdminBadge && badgeW > 0) {
            int bx = titleRect.Right + badgeGap - S(2);
            int by = (hdrH - badgeH) / 2;
            var br = new RectangleF(bx, by, badgeW, badgeH);
            SetupGraphics.FillRounded(g, p.AccentSoft, br, badgeH * 0.5f);
            SetupGraphics.DrawRounded(g, p.Accent, Math.Max(1f, currentDpi / 96f), br, badgeH * 0.5f);
            TextRenderer.DrawText(g, adminBadgeText, ownedBadgeFont ?? Font, new Rectangle(bx, by, badgeW, badgeH),
                p.IsDark ? Color.FromArgb(0x90, 0xCA, 0xF9) : p.AccentPressed,
                TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.NoPrefix);
        }

        // Anti-aliased outer rounded border (visible in headless/Test or fallback mode)
        if (shadowFrame == null) {
            SetupGraphics.DrawRounded(g, active ? p.Border : p.BorderInactive, Math.Max(1f, currentDpi / 96f),
                new RectangleF(0.5f, 0.5f, Math.Max(1f, Width - 1f), Math.Max(1f, Height - 1f)), Math.Max(1f, r - 0.5f));
        }
    }

    protected override void OnActivated(EventArgs e) { active = true; UpdateShadowFrame(); Invalidate(); base.OnActivated(e); }
    protected override void OnDeactivate(EventArgs e) { active = false; UpdateShadowFrame(); Invalidate(); base.OnDeactivate(e); }
    protected override void OnFormClosing(FormClosingEventArgs e) { if (OperationBusy) e.Cancel = true; base.OnFormClosing(e); }
    protected override void OnFormClosed(FormClosedEventArgs e) {
        if (shadowFrame != null) { shadowFrame.Dispose(); shadowFrame = null; }
        base.OnFormClosed(e);
    }

    protected override void Dispose(bool disposing) {
        if (disposing) {
            if (shadowFrame != null) { shadowFrame.Dispose(); shadowFrame = null; }
            if (Visible) { try { Hide(); } catch { } }
            if (Owner != null) { try { Owner = null; } catch { } }
        }
        base.Dispose(disposing);
        if (disposing) {
            if (ownedBodyFont != null) { ownedBodyFont.Dispose(); ownedBodyFont = null; }
            if (ownedHeaderFont != null) { ownedHeaderFont.Dispose(); ownedHeaderFont = null; }
            if (ownedBadgeFont != null) { ownedBadgeFont.Dispose(); ownedBadgeFont = null; }
            if (baseFamily != null) baseFamily.Dispose();
        }
    }

#if TEST
    public void ForceDpiForTest(int dpi, Size? workingArea = null) {
        TestWorkingAreaOverride = workingArea;
        RebuildDpiFontsAndLayout(dpi);
    }
#endif
}
