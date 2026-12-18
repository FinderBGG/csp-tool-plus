using System;
using System.IO;
using System.Linq;
using System.Drawing;
using System.Diagnostics;
using System.Reflection;
using System.Windows.Forms;
using System.Threading.Tasks;

public sealed class SetupActionResult {
    public int Code;
    public string Message;
}

public interface ISetupActions {
    DiscoveryResult FindTargets();
    SetupActionResult Run(string mode, string path);
    void Remember(string path);
    string LastReport { get; }
}

public sealed class SetupActions : ISetupActions {
    public DiscoveryResult FindTargets() { return Runner.FindTargets(null); }
    public SetupActionResult Run(string mode, string path) {
        string message;
        int code = Runner.Run(mode, path, null, out message);
        return new SetupActionResult { Code = code, Message = message };
    }
    public void Remember(string path) { Discovery.Remember(path); }
    public string LastReport { get { return Runner.LastReport; } }
}

public sealed class SetupForm : SetupWindow {
    readonly SetupBrand brand;
    readonly ISetupActions service;
    readonly bool autoSearch;
    readonly PictureBox logo;
    readonly Label titleLabel, subtitleLabel, pathHint, state;
    readonly SetupToggleSwitch themeToggle;
    readonly SetupGroup location, messages;
    readonly SetupStatusPill supportPill;
    readonly SetupPathBox path;
    readonly TextBox status = new TextBox();
    readonly SetupButton[] actionButtons;
    readonly SetupButton installBtn, checkBtn, uninstallBtn, reportBtn;
    readonly SetupButton search, browse, logs, about;
    readonly SetupPillProgress progress;
    Icon ownedIcon;
    Image ownedLogo;
    Font titleFont, boldFont, smallFont;
    int dockDividerX = -1, dockDividerTop, dockDividerBottom;

    public SetupForm() : this(SetupBrand.Current(), null, new SetupActions(), true, null) { }
    public SetupForm(string initialTarget) : this(SetupBrand.Current(), null, new SetupActions(), true, initialTarget) { }

    public SetupForm(SetupBrand identity, SetupPalette theme, ISetupActions actions, bool searchOnOpen, string initialTarget = null)
        : base(theme ?? SetupPalette.Load(identity.Brand),
               identity.ProductName,
               true,
               Engine.IsAdministrator()) {
        brand = identity;
        service = actions;
        autoSearch = searchOnOpen;

        ownedIcon = brand.LoadIcon();
        if (ownedIcon != null) Icon = ownedIcon;

        logo = new PictureBox { SizeMode = PictureBoxSizeMode.Zoom, BackColor = Palette.Window };
        if (ownedIcon != null) { ownedLogo = ownedIcon.ToBitmap(); logo.Image = ownedLogo; }

        titleLabel = new Label { Text = brand.ProductName, ForeColor = Palette.Text, BackColor = Palette.Window, UseMnemonic = false };
        subtitleLabel = new Label {
            Text = "清漆层  ·  " + brand.Version + "  ·  统一安装器（内置笔刷优化）",
            ForeColor = Palette.Muted,
            BackColor = Palette.Window,
            UseMnemonic = false
        };

        themeToggle = new SetupToggleSwitch(Palette, Palette.IsDark);
        themeToggle.CheckedChanged += (s, e) => {
            SwitchPalette(themeToggle.Checked
                ? SetupPalette.ModernDark("manual dark toggle")
                : SetupPalette.ModernLight("manual light toggle"));
        };

        // Card 1: Target Host Card (Image 2 grouped card + Image 4 capsule selector & status pill)
        location = new SetupGroup(Palette, "目标主程序", SetupIcon.Folder);
        supportPill = new SetupStatusPill(Palette);
        location.HeaderRightControl = supportPill;

        path = new SetupPathBox(Palette);
        path.AccessibleName = "主程序路径";
        if (!String.IsNullOrWhiteSpace(initialTarget)) path.Text = initialTarget;
        path.TextChanged += (s, e) => {
            if (!OperationBusy) supportPill.SetState(SupportBadgeState.Neutral, "待检查");
        };

        search = new SetupButton(Palette) {
            Text = "自动查找",
            Variant = SetupButtonVariant.ChipPill,
            VectorIcon = SetupIcon.Search
        };
        browse = new SetupButton(Palette) {
            Text = "浏览…",
            Variant = SetupButtonVariant.ChipPill,
            VectorIcon = SetupIcon.Folder
        };
        search.Click += async (s, e) => await SearchAsync();
        browse.Click += (s, e) => Browse();

        pathHint = new Label {
            Text = "安装将自动先卸载旧版插件，并保留个人设置与备份",
            ForeColor = Palette.Muted,
            BackColor = Palette.Content,
            UseMnemonic = false
        };
        location.Controls.AddRange(new Control[] { supportPill, path, pathHint, search, browse });

        // Card 2: Activity Log Card + integrated status/progress footer row
        messages = new SetupGroup(Palette, "操作记录", SetupIcon.MenuLines);
        logs = new SetupButton(Palette) {
            Text = "报告目录",
            Variant = SetupButtonVariant.GhostTool,
            VectorIcon = SetupIcon.External,
            Enabled = false
        };
        logs.Click += (s, e) => OpenReport();
        messages.HeaderRightControl = logs;

        status.Multiline = true;
        status.ReadOnly = true;
        status.WordWrap = true;
        status.ScrollBars = ScrollBars.None;
        status.HandleCreated += (s, e) => SetupGraphics.ApplyDarkScrollBar(status, Palette.IsDark);
        status.TextChanged += (s, e) => UpdateStatusScrollBars();
        status.BorderStyle = BorderStyle.None;
        status.BackColor = Palette.Content;
        status.ForeColor = Palette.TextBody;
        status.AccessibleName = "操作记录";
        status.Text = "统一安装包内置清漆层核心组件（含笔刷优化、平滑滤镜与 V-HSV）。\r\n\r\n" +
                      "安装前请保存作品并退出所选程序。\r\n点击“安装插件”将自动先卸载/清理旧版插件并备份原文件；个人设置、备份与日志完整保留。";

        state = new Label {
            Text = "就绪",
            ForeColor = Palette.Muted,
            BackColor = Palette.Content,
            UseMnemonic = false
        };
        progress = new SetupPillProgress(Palette) { Visible = false };
        messages.Controls.AddRange(new Control[] { logs, status, state, progress });

        // Bottom Filter-Gallery Action Dock (Image 4 signature: left icon utilities | right full-pill CTAs)
        installBtn = new SetupButton(Palette) {
            Text = "安装插件",
            Variant = SetupButtonVariant.PrimaryPill
        };
        checkBtn = new SetupButton(Palette) {
            Text = "检查兼容性",
            Variant = SetupButtonVariant.SecondaryPill
        };
        uninstallBtn = new SetupButton(Palette) {
            Text = "卸载",
            Variant = SetupButtonVariant.GhostTool,
            VectorIcon = SetupIcon.Reset,
            DangerAccent = true
        };
        reportBtn = new SetupButton(Palette) {
            Text = "诊断",
            Variant = SetupButtonVariant.GhostTool,
            VectorIcon = SetupIcon.Wrench
        };
        about = new SetupButton(Palette) {
            Text = "关于",
            Variant = SetupButtonVariant.GhostTool,
            VectorIcon = SetupIcon.Info
        };

        installBtn.Click += async (s, e) => await RunAsync("install");
        checkBtn.Click += async (s, e) => await RunAsync("check");
        uninstallBtn.Click += async (s, e) => await RunAsync("uninstall");
        reportBtn.Click += async (s, e) => await RunAsync("report");
        about.Click += (s, e) => ShowAbout();

        actionButtons = new[] { installBtn, checkBtn, uninstallBtn, reportBtn };

        Controls.AddRange(new Control[] {
            logo, titleLabel, subtitleLabel, themeToggle,
            location, messages,
            uninstallBtn, reportBtn, about, checkBtn, installBtn
        });

        ApplyDpiLayout();
        UpdateChromeBounds();
        Shown += async (s, e) => { if (autoSearch) await SearchAsync(); };
    }

    protected override void OnPaletteChanged() {
        base.OnPaletteChanged();
        if (logo == null) return;
        logo.BackColor = Palette.Window;
        titleLabel.BackColor = Palette.Window;
        titleLabel.ForeColor = Palette.Text;
        subtitleLabel.BackColor = Palette.Window;
        subtitleLabel.ForeColor = Palette.Muted;
        themeToggle.SetPalette(Palette);

        location.SetPalette(Palette);
        supportPill.SetPalette(Palette);
        path.SetPalette(Palette);
        search.SetPalette(Palette);
        browse.SetPalette(Palette);
        pathHint.BackColor = Palette.Content;
        pathHint.ForeColor = Palette.Muted;

        messages.SetPalette(Palette);
        logs.SetPalette(Palette);
        status.BackColor = Palette.Content;
        status.ForeColor = Palette.TextBody;
        SetupGraphics.ApplyDarkScrollBar(status, Palette.IsDark);
        state.BackColor = Palette.Content;
        state.ForeColor = Palette.Muted;
        progress.SetPalette(Palette);

        foreach (var b in actionButtons) b.SetPalette(Palette);
        about.SetPalette(Palette);
        Invalidate();
    }

    void UpdateStatusScrollBars() {
        if (status.ClientSize.Width <= 16 || status.ClientSize.Height <= 16) return;
        int availW = Math.Max(32, status.ClientSize.Width - S(6));
        var measured = DpiSupport.MeasureWrapped(status.Text, status.Font, availW);
        var needed = measured.Height > status.ClientSize.Height - S(2) ? ScrollBars.Vertical : ScrollBars.None;
        if (status.ScrollBars != needed) status.ScrollBars = needed;
    }

    protected override void ApplyDpiLayout() {
        if (location == null || messages == null || actionButtons == null) return;

        SuspendLayout();
        location.SuspendLayout();
        messages.SuspendLayout();
        try {
            var nextTitleFont = MakeFont(15.5f, FontStyle.Bold);
            var nextBoldFont = MakeFont(9.5f, FontStyle.Bold);
            var nextSmallFont = MakeFont(8.5f, FontStyle.Regular);
            var oldTitle = titleFont;
            var oldBold = boldFont;
            var oldSmall = smallFont;
            titleFont = nextTitleFont;
            boldFont = nextBoldFont;
            smallFont = nextSmallFont;

            titleLabel.Font = titleFont;
            subtitleLabel.Font = smallFont;
            pathHint.Font = smallFont;
            status.Font = Font;
            state.Font = smallFont;

            location.UpdateDpi(CurrentDpi, Font, boldFont);
            messages.UpdateDpi(CurrentDpi, Font, boldFont);
            supportPill.UpdateDpi(CurrentDpi, smallFont);
            path.UpdateDpiMetrics(CurrentDpi, Font);
            search.UpdateDpi(CurrentDpi, smallFont);
            browse.UpdateDpi(CurrentDpi, smallFont);
            logs.UpdateDpi(CurrentDpi, smallFont);

            installBtn.UpdateDpi(CurrentDpi, boldFont);
            checkBtn.UpdateDpi(CurrentDpi, Font);
            uninstallBtn.UpdateDpi(CurrentDpi, smallFont);
            reportBtn.UpdateDpi(CurrentDpi, smallFont);
            about.UpdateDpi(CurrentDpi, smallFont);

            var wa = GetWorkingAreaSize();
            int maxWinW = Math.Max(S(460), wa.Width - S(20));
            int maxWinH = Math.Max(S(340), wa.Height - S(20));
            bool compactH = wa.Height < S(540);

            int padOuter = compactH ? S(10) : S(18);
            int padCard = compactH ? S(8) : S(14);
            int secGap = compactH ? S(6) : S(12);
            int rowGap = compactH ? S(5) : S(10);
            int btnGap = compactH ? S(5) : S(8);

            // Measure dock controls first to determine natural single-row width
            int pillMinH = compactH ? 28 : 35;
            var installSz = installBtn.MeasureIdealSize(CurrentDpi, 114, pillMinH);
            var checkSz = checkBtn.MeasureIdealSize(CurrentDpi, 112, pillMinH);
            int pillH = Math.Max(installSz.Height, checkSz.Height);

            var unSz = uninstallBtn.MeasureIdealSize(CurrentDpi, 64, compactH ? 26 : 30);
            var repSz = reportBtn.MeasureIdealSize(CurrentDpi, 64, compactH ? 26 : 30);
            var abtSz = about.MeasureIdealSize(CurrentDpi, 56, compactH ? 26 : 30);
            int toolH = Math.Max(unSz.Height, Math.Max(repSz.Height, abtSz.Height));
            int toolGap = S(2);
            int leftToolsW = unSz.Width + toolGap + repSz.Width + toolGap + abtSz.Width;
            int rightPillsW = checkSz.Width + S(10) + installSz.Width;
            int dockSingleRowMinW = leftToolsW + S(24) + rightPillsW;

            var searchSz = search.MeasureIdealSize(CurrentDpi, 88, compactH ? 24 : 28);
            var browseSz = browse.MeasureIdealSize(CurrentDpi, 78, compactH ? 24 : 28);
            int chipH = Math.Max(searchSz.Height, browseSz.Height);

            var toggleSz = themeToggle.MeasureIdealSize(CurrentDpi);
            var titleSz = DpiSupport.MeasureSingleLine(titleLabel.Text, titleFont);
            var subSz = DpiSupport.MeasureSingleLine(subtitleLabel.Text, smallFont);
            int logoSz = compactH ? S(30) : S(34);
            int logoGap = S(10);
            int headerMinW = logoSz + logoGap + Math.Max(titleSz.Width, subSz.Width) + S(16) + toggleSz.Width;

            int desiredContentW = Math.Max(S(584), Math.Max(dockSingleRowMinW, headerMinW));
            int totalW = Math.Min(maxWinW, desiredContentW + padOuter * 2);
            int contentW = Math.Max(S(320), totalW - padOuter * 2);

            // 1. Brand strip (Logo + Title/Subtitle + Moon/Sun Dark Toggle matching Image 2)
            int y = ChromeHeight + (compactH ? S(6) : S(14));
            int toggleX = padOuter + contentW - toggleSz.Width;
            int textX = padOuter + logoSz + logoGap;
            int textAvailW = Math.Max(S(140), toggleX - textX - S(10));
            int titleH = titleSz.Height + S(2);
            int subH = (subSz.Width <= textAvailW
                ? subSz.Height
                : DpiSupport.MeasureWrapped(subtitleLabel.Text, smallFont, textAvailW).Height) + S(2);
            int brandH = Math.Max(Math.Max(logoSz, toggleSz.Height), titleH + S(1) + subH);

            logo.SetBounds(padOuter, y + (brandH - logoSz) / 2, logoSz, logoSz);
            titleLabel.SetBounds(textX, y, textAvailW, titleH);
            subtitleLabel.SetBounds(textX, y + titleH + S(1), textAvailW, subH);
            themeToggle.SetBounds(toggleX, y + (brandH - toggleSz.Height) / 2, toggleSz.Width, toggleSz.Height);
            y += brandH + secGap;

            // 2. Card 1: Target Host Card ("目标主程序")
            int cardInnerW = Math.Max(S(200), contentW - padCard * 2);
            int locHdrH = location.TitleHeight;
            var pillSz = supportPill.MeasureIdealSize(CurrentDpi);
            int maxPillW = Math.Max(S(64), contentW - location.HeaderTitleRight - S(18));
            int actualPillW = Math.Min(pillSz.Width, maxPillW);
            int actualPillH = Math.Min(pillSz.Height, Math.Max(S(20), locHdrH - S(8)));
            supportPill.SetBounds(contentW - padCard - actualPillW, (locHdrH - actualPillH) / 2, actualPillW, actualPillH);

            int locTop = location.ContentTop;
            int pathH = Math.Max(path.ItemHeight + (compactH ? S(4) : S(6)), compactH ? S(28) : S(34));
            path.SetBounds(padCard, locTop, cardInnerW, pathH);

            int subRowY = locTop + pathH + rowGap;
            int browseX = padCard + cardInnerW - browseSz.Width;
            int searchX = browseX - btnGap - searchSz.Width;
            var hintSz = DpiSupport.MeasureSingleLine(pathHint.Text, smallFont);
            int hintAvailW = searchX - padCard - S(8);
            int locH;
            if (hintAvailW >= hintSz.Width) {
                int hintH = hintSz.Height + S(2);
                pathHint.SetBounds(padCard, subRowY + (chipH - hintH) / 2, hintAvailW, hintH);
                search.SetBounds(searchX, subRowY, searchSz.Width, chipH);
                browse.SetBounds(browseX, subRowY, browseSz.Width, chipH);
                locH = subRowY + chipH + padCard;
            } else {
                int hintH = DpiSupport.MeasureWrapped(pathHint.Text, smallFont, cardInnerW).Height + S(2);
                pathHint.SetBounds(padCard, subRowY, cardInnerW, hintH);
                int chipY = subRowY + hintH + S(6);
                search.SetBounds(searchX, chipY, searchSz.Width, chipH);
                browse.SetBounds(browseX, chipY, browseSz.Width, chipH);
                locH = chipY + chipH + padCard;
            }
            location.SetBounds(padOuter, y, contentW, locH);
            y += locH + secGap;

            // 3. Calculate Bottom Action Dock height so Card 2 fills remaining ideal vertical budget cleanly
            bool singleRowDock = contentW >= dockSingleRowMinW;
            int dockH = singleRowDock ? Math.Max(pillH, toolH) : (toolH + S(8) + pillH);
            int bottomPad = compactH ? S(10) : S(16);

            // 4. Card 2: Activity Log Card ("操作记录") + embedded status/progress footer row
            int msgHdrH = messages.TitleHeight;
            var logsSz = logs.MeasureIdealSize(CurrentDpi, 76, 22);
            int logsH = Math.Min(logsSz.Height, Math.Max(S(22), msgHdrH - S(6)));
            int logsW = Math.Min(logsSz.Width, Math.Max(S(64), contentW - messages.HeaderTitleRight - S(18)));
            logs.SetBounds(contentW - padCard - logsW, (msgHdrH - logsH) / 2, logsW, logsH);

            int stateLineH = Math.Max(DpiSupport.MeasureSingleLine("操作完成，请查看记录Ag", smallFont).Height + S(2), S(16));
            int cardFooterPad = compactH ? S(4) : S(8);
            int cardFooterH = stateLineH + cardFooterPad * 2;

            int minStatusH = Font.Height * (compactH ? 2 : 3) + S(6);
            int idealStatusH = compactH ? S(84) : S(136);
            int msgTop = messages.ContentTop;
            int minMsgH = msgTop + minStatusH + (compactH ? S(6) : padCard) + cardFooterH;
            int idealMsgH = msgTop + idealStatusH + padCard + cardFooterH;
            int maxMsgH = maxWinH - (y + secGap + dockH + bottomPad);
            int msgH = Math.Max(minMsgH, Math.Min(idealMsgH, maxMsgH));

            int footerDivY = msgH - cardFooterH;
            int statusH = Math.Max(Font.Height * 2, footerDivY - msgTop - S(6));
            messages.SetBounds(padOuter, y, contentW, msgH);
            messages.SetExtraDividers(footerDivY);
            status.SetBounds(padCard, msgTop, cardInnerW, statusH);

            int progW = Math.Min(S(140), Math.Max(S(80), cardInnerW / 3));
            int progH = Math.Max(S(6), 5);
            int stateY = footerDivY + (cardFooterH - stateLineH) / 2;
            state.SetBounds(padCard, stateY, Math.Max(S(100), cardInnerW - progW - S(12)), stateLineH);
            progress.SetBounds(contentW - padCard - progW, footerDivY + (cardFooterH - progH) / 2, progW, progH);

            y += msgH + secGap;

            // 5. Place Bottom Filter-Gallery Action Dock
            if (singleRowDock) {
                int toolY = y + (dockH - toolH) / 2;
                int pillY = y + (dockH - pillH) / 2;
                int tx = padOuter;
                uninstallBtn.SetBounds(tx, toolY, unSz.Width, toolH); tx += unSz.Width + toolGap;
                reportBtn.SetBounds(tx, toolY, repSz.Width, toolH); tx += repSz.Width + toolGap;
                about.SetBounds(tx, toolY, abtSz.Width, toolH);

                int instX = padOuter + contentW - installSz.Width;
                int chkX = instX - S(10) - checkSz.Width;
                checkBtn.SetBounds(chkX, pillY, checkSz.Width, pillH);
                installBtn.SetBounds(instX, pillY, installSz.Width, pillH);

                // Subtle Filter-Gallery vertical hairline separating left utilities from right pill CTAs
                dockDividerX = Math.Min(chkX - S(14), Math.Max(about.Right + S(10), (about.Right + chkX) / 2));
                dockDividerTop = y + S(5);
                dockDividerBottom = y + dockH - S(5);
            } else {
                dockDividerX = -1;
                int tx = padOuter;
                uninstallBtn.SetBounds(tx, y, unSz.Width, toolH); tx += unSz.Width + toolGap;
                reportBtn.SetBounds(tx, y, repSz.Width, toolH); tx += repSz.Width + toolGap;
                about.SetBounds(tx, y, abtSz.Width, toolH);

                int pillY = y + toolH + S(8);
                int instX = padOuter + contentW - installSz.Width;
                int chkX = instX - S(10) - checkSz.Width;
                checkBtn.SetBounds(chkX, pillY, checkSz.Width, pillH);
                installBtn.SetBounds(instX, pillY, installSz.Width, pillH);
            }

            ClientSize = new Size(totalW, y + dockH + bottomPad);
            UpdateStatusScrollBars();

            if (oldTitle != null && !ReferenceEquals(oldTitle, titleFont)) oldTitle.Dispose();
            if (oldBold != null && !ReferenceEquals(oldBold, boldFont)) oldBold.Dispose();
            if (oldSmall != null && !ReferenceEquals(oldSmall, smallFont)) oldSmall.Dispose();
        } finally {
            messages.ResumeLayout(true);
            location.ResumeLayout(true);
            ResumeLayout(true);
        }
    }

    protected override void OnPaint(PaintEventArgs e) {
        base.OnPaint(e);
        if (dockDividerX > 0 && dockDividerBottom > dockDividerTop) {
            using (var pen = new Pen(Palette.DockDivider, 1f))
                e.Graphics.DrawLine(pen, dockDividerX, dockDividerTop, dockDividerX, dockDividerBottom);
        }
    }

    bool Begin(string message) {
        if (OperationBusy) return false;
        OperationBusy = true;
        state.Text = message;
        progress.Visible = true;
        progress.Running = true;
        path.Enabled = false; browse.Enabled = false; search.Enabled = false; about.Enabled = false; logs.Enabled = false;
        themeToggle.Enabled = false;
        CloseButton.Enabled = false;
        MinimizeButton.Enabled = false;
        foreach (var b in actionButtons) b.Enabled = false;
        UseWaitCursor = true;
        return true;
    }

    void End(string message) {
        OperationBusy = false;
        state.Text = message;
        progress.Running = false;
        progress.Visible = false;
        path.Enabled = true; browse.Enabled = true; search.Enabled = true; about.Enabled = true;
        themeToggle.Enabled = true;
        CloseButton.Enabled = true;
        MinimizeButton.Enabled = true;
        foreach (var b in actionButtons) b.Enabled = true;
        logs.Enabled = !String.IsNullOrEmpty(service.LastReport) && Directory.Exists(service.LastReport);
        UseWaitCursor = false;
    }

    public async Task SearchAsync() {
        if (!Begin("正在自动查找主程序…")) return;
        try {
            var found = await Task.Run(() => service.FindTargets());
            string selected = path.Text;
            path.Items.Clear();
            foreach (var target in found.Targets.OrderBy(t =>
                String.Equals(Path.GetFileName(t.Path), "CLIPStudioPaint.exe", StringComparison.OrdinalIgnoreCase) ? 0 :
                Path.GetFileName(t.Path).StartsWith("UDM", StringComparison.OrdinalIgnoreCase) ? 1 : 2)
                .ThenBy(t => t.Path, StringComparer.OrdinalIgnoreCase))
                path.Items.Add(target.Path);
            path.RefreshDropDownWidth();
            if (!String.IsNullOrWhiteSpace(selected)) path.Text = selected;
            else if (path.Items.Count > 0) path.SelectedIndex = 0;
            supportPill.SetState(SupportBadgeState.Neutral, "待检查");
            status.Text = path.Items.Count == 0
                ? "未找到主程序。请浏览选择主程序 EXE，或直接输入完整路径。"
                : "找到 " + path.Items.Count + " 个主程序路径，可在上方胶囊下拉菜单中选择。\r\n建议先点击“检查兼容性”确认是否支持，再安装插件。";
            if (found.SearchLimited) status.AppendText("\r\n已达到搜索范围；其他目录请手动选择。");
            End("查找完成");
        } catch (Exception e) {
            status.Text = "自动查找未完成，可手动选择 EXE。\r\n" + e.Message;
            End("查找未完成");
        }
    }

    bool TryPromptElevation(string selected) {
#if TEST
        return false;
#else
        if (Engine.IsAdministrator()) return false;
        string root;
        try { root = Engine.Root(selected); } catch { return false; }
        if (!Directory.Exists(root) || Engine.CanWriteDirectory(root)) return false;
        using (var dialog = new SetupTextDialog(Palette, brand.ProductName + " · 需要管理员权限",
            "目标目录受系统保护（无写入权限）：\r\n" + root + "\r\n\r\n是否以管理员身份重新启动安装器，并自动定位此主程序？", true)) {
            if (dialog.ShowDialog(this) != DialogResult.OK) {
                status.Text = "目标目录需要管理员权限，已取消操作，未修改任何文件。";
                return true;
            }
        }
        try {
            var psi = new ProcessStartInfo(Assembly.GetExecutingAssembly().Location,
                "--gui-target " + TrialMonitor.QuoteArgument(selected)) {
                UseShellExecute = true,
                Verb = "runas"
            };
            Process.Start(psi);
            Close();
            return true;
        } catch (System.ComponentModel.Win32Exception ex) {
            if (ex.NativeErrorCode == 1223)
                status.Text = "已取消管理员授权（UAC），未修改任何文件。";
            else
                status.Text = "无法以管理员身份重启安装器：" + ex.Message + "\r\n请关闭后右键选择“以管理员身份运行”。";
            return true;
        } catch (Exception ex) {
            status.Text = "无法以管理员身份重启安装器：" + ex.Message + "\r\n请关闭后右键选择“以管理员身份运行”。";
            return true;
        }
#endif
    }

    public async Task RunAsync(string mode) {
        if (OperationBusy) return;
        if (String.IsNullOrWhiteSpace(path.Text)) { status.Text = "请先选择主程序或输入完整路径。"; path.Focus(); return; }
        string selected = path.Text;
        if ((mode == "install" || mode == "uninstall") && TryPromptElevation(selected)) return;
        if (mode == "uninstall" && !ConfirmUninstall()) return;
        if (mode == "check") supportPill.SetState(SupportBadgeState.Busy, "检查中…");
        if (!Begin(mode == "install" ? "正在备份并安装…" : mode == "uninstall" ? "正在卸载并恢复…" : mode == "report" ? "正在收集诊断…" : "正在检查兼容性…")) return;
        try {
            var result = await Task.Run(() => service.Run(mode, selected));
            string msg = result.Message ?? "";
            status.Text = msg;
            if (mode == "check") {
                if (msg.Contains("支持当前主程序") && !msg.Contains("不支持当前主程序"))
                    supportPill.SetState(SupportBadgeState.Supported, "支持当前主程序");
                else if (msg.Contains("不支持当前主程序"))
                    supportPill.SetState(SupportBadgeState.Unsupported, "不支持当前主程序");
                else
                    supportPill.SetState(SupportBadgeState.Neutral, "检查未完成");
                ApplyDpiLayout();
            } else if (mode == "install" && result.Code == 0) {
                supportPill.SetState(SupportBadgeState.Supported, "支持当前主程序");
                ApplyDpiLayout();
            }
            if (result.Code == 0) service.Remember(selected);
            End(result.Code == 0 ? (mode == "install" ? "安装完成" : "操作完成") : "操作未完成，请查看记录");
            if (mode == "install" && result.Code == 0) PromptLaunchInstalledHost(selected);
        } catch (Exception e) {
            status.Text = "操作未完成：" + e.Message;
            if (mode == "check") supportPill.SetState(SupportBadgeState.Neutral, "检查未完成");
            End("操作未完成，请查看记录");
        }
    }

    void PromptLaunchInstalledHost(string selected) {
        if (String.IsNullOrWhiteSpace(selected)) return;
#if TEST
        if (TestLaunchConfirm == null) return;
        if (!TestLaunchConfirm(selected)) return;
        if (TestLaunchAction != null) TestLaunchAction(selected);
        TestClosed = true;
        if (IsHandleCreated && Visible) Close();
        return;
#else
        if (!File.Exists(selected)) return;
        using (var dialog = new SetupTextDialog(Palette, brand.ProductName + " · 安装完成",
            "插件已安装成功！\r\n\r\n是否立即启动以下软件？\r\n" + selected + "\r\n\r\n选择“是”将启动软件并自动关闭此安装器。",
            true, "是", "否", true)) {
            if (dialog.ShowDialog(this) != DialogResult.OK) return;
        }
        try {
            var psi = new ProcessStartInfo(selected) {
                WorkingDirectory = Path.GetDirectoryName(selected) ?? "",
                UseShellExecute = true
            };
            Process.Start(psi);
            Close();
        } catch (Exception ex) {
            status.Text = "插件已安装成功，但无法自动启动软件：" + ex.Message;
        }
#endif
    }

    bool ConfirmUninstall() {
        using (var dialog = new SetupTextDialog(Palette, brand.ProductName + " · 卸载确认",
            "确定要卸载并恢复安装前的插件文件与配置吗？\r\n\r\n您的个人设置、历史备份及运行日志均会完整保留。", true))
            return dialog.ShowDialog(this) == DialogResult.OK;
    }

    void Browse() {
        if (OperationBusy) return;
        using (var dialog = new OpenFileDialog { Filter = "可执行程序 (*.exe)|*.exe|所有文件 (*.*)|*.*", Title = "选择主程序（文件名不限）", CheckFileExists = true })
            if (dialog.ShowDialog(this) == DialogResult.OK) { path.Text = dialog.FileName; service.Remember(dialog.FileName); }
    }

    void OpenReport() {
        if (OperationBusy) return;
        try {
            string report = service.LastReport;
            if (!String.IsNullOrEmpty(report) && Directory.Exists(report))
                Process.Start(new ProcessStartInfo(report) { UseShellExecute = true });
        } catch (Exception e) {
            status.Text = "无法打开报告目录：" + e.Message;
        }
    }

    void ShowAbout() {
        using (var dialog = new SetupTextDialog(Palette, brand.ProductName + " · 关于",
            brand.ProductName + "\r\n清漆层 " + brand.Version + "（统一安装器 · 内置笔刷优化）\r\n\r\n" + SetupBrand.Notices(), false))
            dialog.ShowDialog(this);
    }

    protected override void Dispose(bool disposing) {
        if (disposing) {
            if (ownedLogo != null) ownedLogo.Dispose();
            if (ownedIcon != null) ownedIcon.Dispose();
            if (titleFont != null) titleFont.Dispose();
            if (boldFont != null) boldFont.Dispose();
            if (smallFont != null) smallFont.Dispose();
        }
        base.Dispose(disposing);
    }

#if TEST
    public string SelectedPath { get { return path.Text; } set { path.Text = value; } }
    public string StatusText { get { return status.Text; } }
    public bool MutationsEnabled { get { return path.Enabled && browse.Enabled && search.Enabled && actionButtons.All(b => b.Enabled); } }
    public SetupGroup LocationGroupControl { get { return location; } }
    public SetupGroup MessagesGroupControl { get { return messages; } }
    public SetupPathBox PathBoxControl { get { return path; } }
    public SetupStatusPill SupportPillControl { get { return supportPill; } }
    public SetupToggleSwitch ThemeToggleControl { get { return themeToggle; } }
    public Func<string, bool> TestLaunchConfirm;
    public Action<string> TestLaunchAction;
    public bool TestClosed { get; private set; }
#endif
}

// CSP 5.x Filter-Gallery styled modal dialog (rounded non-Win32 sheet + #424242 message card + bottom full-pill buttons)
public sealed class SetupTextDialog : SetupWindow {
    readonly bool isConfirmation;
    readonly SetupGroup card;
    readonly TextBox text;
    readonly SetupButton ok;
    readonly SetupButton cancel;
    Font boldFont;

    public SetupTextDialog(SetupPalette palette, string title, string content, bool confirmation,
        string okText = "确定", string cancelText = "取消", bool defaultAccept = false)
        : base(palette, title, false, false) {
        isConfirmation = confirmation;
        ShowInTaskbar = false;
        StartPosition = FormStartPosition.CenterParent;

        card = new SetupGroup(palette, "");
        text = new TextBox {
            Text = content,
            Multiline = true,
            ReadOnly = true,
            WordWrap = true,
            BorderStyle = BorderStyle.None,
            ScrollBars = ScrollBars.None,
            BackColor = palette.Content,
            ForeColor = palette.TextBody
        };
        text.HandleCreated += (s, e) => SetupGraphics.ApplyDarkScrollBar(text, Palette.IsDark);
        card.Controls.Add(text);

        ok = new SetupButton(palette) {
            Text = String.IsNullOrEmpty(okText) ? "确定" : okText,
            Variant = SetupButtonVariant.PrimaryPill,
            DialogResult = DialogResult.OK
        };
        Controls.Add(card);
        Controls.Add(ok);
        AcceptButton = ok;

        if (confirmation) {
            cancel = new SetupButton(palette) {
                Text = String.IsNullOrEmpty(cancelText) ? "取消" : cancelText,
                Variant = SetupButtonVariant.SecondaryPill,
                DialogResult = DialogResult.Cancel
            };
            Controls.Add(cancel);
            CancelButton = cancel;
            ActiveControl = defaultAccept ? ok : cancel;
        } else {
            CancelButton = ok;
            ActiveControl = ok;
            text.Select(0, 0);
        }

        ApplyDpiLayout();
        UpdateChromeBounds();
    }

    protected override void ApplyDpiLayout() {
        if (card == null || text == null || ok == null) return;
        SuspendLayout();
        card.SuspendLayout();
        try {
            var nextBold = MakeFont(9.5f, FontStyle.Bold);
            var oldBold = boldFont;
            boldFont = nextBold;

            text.Font = Font;
            card.UpdateDpi(CurrentDpi, Font);
            ok.UpdateDpi(CurrentDpi, boldFont);
            if (cancel != null) cancel.UpdateDpi(CurrentDpi, Font);

            var wa = GetWorkingAreaSize();
            int maxWinW = Math.Max(S(360), wa.Width - S(32));
            int maxWinH = Math.Max(S(220), wa.Height - S(32));
            bool compactH = wa.Height < S(480);

            int padOuter = compactH ? S(12) : S(16);
            int padCard = compactH ? S(10) : S(14);
            int secGap = compactH ? S(10) : S(14);
            int btnGap = S(10);

            var okSz = ok.MeasureIdealSize(CurrentDpi, 104, compactH ? 30 : 34);
            var cancelSz = cancel != null ? cancel.MeasureIdealSize(CurrentDpi, 104, compactH ? 30 : 34) : okSz;
            int btnW = Math.Max(okSz.Width, cancelSz.Width);
            int btnH = Math.Max(okSz.Height, cancelSz.Height);

            int minButtonsW = cancel != null ? (btnW * 2 + btnGap) : btnW;
            int desiredContentW = Math.Max(S(460), minButtonsW);
            int totalW = Math.Min(maxWinW, desiredContentW + padOuter * 2);
            int contentW = Math.Max(S(240), totalW - padOuter * 2);
            int textW = Math.Max(S(180), contentW - padCard * 2);

            int topY = ChromeHeight + secGap;
            int desiredTextH;
            if (isConfirmation) {
                var measured = DpiSupport.MeasureWrapped(text.Text, Font, Math.Max(40, textW - SystemInformation.VerticalScrollBarWidth - S(8)));
                desiredTextH = Math.Max(S(92), measured.Height + S(18));
            } else {
                desiredTextH = compactH ? S(200) : S(280);
            }
            int maxCardH = Math.Max(S(76), maxWinH - topY - secGap - btnH - padOuter);
            int cardH = Math.Min(desiredTextH + padCard * 2, maxCardH);
            int textH = Math.Max(Font.Height * 2, cardH - padCard * 2);

            card.SetBounds(padOuter, topY, contentW, cardH);
            text.SetBounds(padCard, padCard, textW, textH);
            var wrapped = DpiSupport.MeasureWrapped(text.Text, Font, Math.Max(32, textW - S(6)));
            var neededScroll = wrapped.Height > textH - S(2) ? ScrollBars.Vertical : ScrollBars.None;
            if (text.ScrollBars != neededScroll) text.ScrollBars = neededScroll;
            SetupGraphics.ApplyDarkScrollBar(text, Palette.IsDark);

            int btnY = topY + cardH + secGap;
            int okX = padOuter + contentW - btnW;
            ok.SetBounds(okX, btnY, btnW, btnH);
            if (cancel != null) {
                cancel.SetBounds(okX - btnGap - btnW, btnY, btnW, btnH);
            }

            ClientSize = new Size(totalW, btnY + btnH + padOuter);
            if (oldBold != null && !ReferenceEquals(oldBold, boldFont)) oldBold.Dispose();
        } finally {
            card.ResumeLayout(true);
            ResumeLayout(true);
        }
    }

    protected override void Dispose(bool disposing) {
        if (disposing && boldFont != null) boldFont.Dispose();
        base.Dispose(disposing);
    }
}
