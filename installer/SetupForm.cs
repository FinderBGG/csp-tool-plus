using System;
using System.IO;
using System.Linq;
using System.Drawing;
using System.Diagnostics;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Windows.Forms;
using System.Threading.Tasks;

public sealed class SetupActionResult {
    public int Code;
    public string Message;
    public string NormalizedTarget;
    public HostSupportState SupportState = HostSupportState.Unknown;
    public DeploymentOutcome Outcome = DeploymentOutcome.None;
    public VerificationState Verification = VerificationState.NotApplicable;
    public bool PendingActionRequired;
    public string TrialNotice;
    public string InstallationId;
}

public interface ISetupActions {
    DiscoveryResult FindTargets();
    SetupActionResult Run(string mode, string path, bool allowUnsupportedTrial = false);
    void Remember(string path);
    string LastReport { get; }
}

public sealed class SetupActions : ISetupActions {
    public DiscoveryResult FindTargets() { return Runner.FindTargets(null); }
    public SetupActionResult Run(string mode, string path, bool allowUnsupportedTrial = false) {
        var r = Runner.RunDetailed(mode, path, null, allowUnsupportedTrial, true);
        return new SetupActionResult {
            Code = r.ExitCode,
            Message = r.Message,
            NormalizedTarget = r.NormalizedTarget,
            SupportState = r.SupportState,
            Outcome = r.Outcome,
            Verification = r.Verification,
            PendingActionRequired = r.PendingActionRequired,
            TrialNotice = r.TrialNotice,
            InstallationId = r.InstallationId
        };
    }
    public void Remember(string path) { Discovery.Remember(path); }
    public string LastReport { get { return Runner.LastReport; } }
}

// S08: De-elevated process launch via desktop Shell (explorer.exe) medium-integrity token
// with explicit integrity-level verification, desktop-user environment block, and cross-account runtime dir lookup.
public sealed class TokenIdentityInfo {
    public string UserSid;
    public uint SessionId;
    public uint IntegrityRid;
    public bool IsElevated;
}

public static class HostLauncher {
    public const uint SECURITY_MANDATORY_LOW_RID = 0x1000;
    public const uint SECURITY_MANDATORY_MEDIUM_RID = 0x2000;
    public const uint SECURITY_MANDATORY_HIGH_RID = 0x3000;
    public const uint SECURITY_MANDATORY_SYSTEM_RID = 0x4000;

    const uint PROCESS_QUERY_INFORMATION = 0x0400;
    const uint TOKEN_DUPLICATE = 0x0002;
    const uint TOKEN_QUERY = 0x0008;
    const uint TOKEN_ASSIGN_PRIMARY = 0x0001;
    const uint TOKEN_ADJUST_DEFAULT = 0x0080;
    const uint TOKEN_ADJUST_SESSIONID = 0x0100;
    const uint CREATE_UNICODE_ENVIRONMENT = 0x00000400;
    const uint LOGON_WITH_PROFILE = 0x00000001;
    const int SecurityImpersonation = 2;
    const int TokenPrimary = 1;
    const int TokenUserClass = 1;
    const int TokenSessionIdClass = 12;
    const int TokenElevationClass = 20;
    const int TokenIntegrityLevelClass = 25;

    static readonly Guid FOLDERID_LocalAppData = new Guid("F1B32785-6FBA-4FCF-9D55-7B8E7F157091");

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct STARTUPINFO {
        public int cb;
        public string lpReserved;
        public string lpDesktop;
        public string lpTitle;
        public int dwX, dwY, dwXSize, dwYSize, dwXCountChars, dwYCountChars, dwFillAttribute, dwFlags;
        public short wShowWindow, cbReserved2;
        public IntPtr lpReserved2, hStdInput, hStdOutput, hStdError;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct PROCESS_INFORMATION {
        public IntPtr hProcess, hThread;
        public int dwProcessId, dwThreadId;
    }

    [DllImport("user32.dll"), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    static extern IntPtr GetShellWindow();

    [DllImport("user32.dll", SetLastError = true), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint lpdwProcessId);

    [DllImport("kernel32.dll", SetLastError = true), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    static extern IntPtr OpenProcess(uint dwDesiredAccess, bool bInheritHandle, uint dwProcessId);

    [DllImport("kernel32.dll"), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    static extern IntPtr GetCurrentProcess();

    [DllImport("advapi32.dll", SetLastError = true), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    static extern bool OpenProcessToken(IntPtr ProcessHandle, uint DesiredAccess, out IntPtr TokenHandle);

    [DllImport("advapi32.dll", SetLastError = true), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    static extern bool GetTokenInformation(IntPtr TokenHandle, int TokenInformationClass, IntPtr TokenInformation, int TokenInformationLength, out int ReturnLength);

    [DllImport("advapi32.dll", SetLastError = true, CharSet = CharSet.Unicode), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    static extern bool ConvertSidToStringSidW(IntPtr pSid, out IntPtr stringSid);

    [DllImport("advapi32.dll"), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    static extern IntPtr GetSidSubAuthorityCount(IntPtr pSid);

    [DllImport("advapi32.dll"), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    static extern IntPtr GetSidSubAuthority(IntPtr pSid, uint nSubAuthority);

    [DllImport("advapi32.dll", SetLastError = true), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    static extern bool DuplicateTokenEx(IntPtr hExistingToken, uint dwDesiredAccess, IntPtr lpTokenAttributes,
        int ImpersonationLevel, int TokenType, out IntPtr phNewToken);

    [DllImport("advapi32.dll", SetLastError = true, CharSet = CharSet.Unicode), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    static extern bool CreateProcessWithTokenW(IntPtr hToken, uint dwLogonFlags, string lpApplicationName,
        string lpCommandLine, uint dwCreationFlags, IntPtr lpEnvironment, string lpCurrentDirectory,
        ref STARTUPINFO lpStartupInfo, out PROCESS_INFORMATION lpProcessInformation);

    [DllImport("userenv.dll", SetLastError = true), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    static extern bool CreateEnvironmentBlock(out IntPtr lpEnvironment, IntPtr hToken, bool bInherit);

    [DllImport("userenv.dll", SetLastError = true), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    static extern bool DestroyEnvironmentBlock(IntPtr lpEnvironment);

    [DllImport("shell32.dll", CharSet = CharSet.Unicode), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    static extern int SHGetKnownFolderPath(ref Guid rfid, uint dwFlags, IntPtr hToken, out IntPtr ppszPath);

    [DllImport("kernel32.dll"), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    static extern IntPtr LocalFree(IntPtr hMem);

    [DllImport("kernel32.dll"), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    static extern bool CloseHandle(IntPtr hObject);

    public static bool ValidateDeElevatedToken(uint integrityRid, out string reason) {
        if (integrityRid == 0) {
            reason = "Unable to determine desktop shell token integrity level; refusing auto-launch.";
            return false;
        }
        if (integrityRid > SECURITY_MANDATORY_MEDIUM_RID) {
            reason = String.Format("Desktop shell token is elevated (integrity=0x{0:X}); refusing to launch host with elevated privileges.", integrityRid);
            return false;
        }
        reason = null;
        return true;
    }

    static TokenIdentityInfo InspectTokenHandle(IntPtr hToken) {
        var info = new TokenIdentityInfo();
        if (hToken == IntPtr.Zero) return info;

        // 1. User SID
        int len = 0;
        GetTokenInformation(hToken, TokenUserClass, IntPtr.Zero, 0, out len);
        if (len > 0) {
            IntPtr buf = Marshal.AllocHGlobal(len);
            try {
                if (GetTokenInformation(hToken, TokenUserClass, buf, len, out len)) {
                    IntPtr pSid = Marshal.ReadIntPtr(buf);
                    IntPtr pStr;
                    if (pSid != IntPtr.Zero && ConvertSidToStringSidW(pSid, out pStr)) {
                        try { info.UserSid = Marshal.PtrToStringUni(pStr); }
                        finally { LocalFree(pStr); }
                    }
                }
            } finally { Marshal.FreeHGlobal(buf); }
        }

        // 2. Session ID
        IntPtr sessBuf = Marshal.AllocHGlobal(4);
        try {
            if (GetTokenInformation(hToken, TokenSessionIdClass, sessBuf, 4, out len))
                info.SessionId = unchecked((uint)Marshal.ReadInt32(sessBuf));
        } finally { Marshal.FreeHGlobal(sessBuf); }

        // 3. Elevation flag
        IntPtr elevBuf = Marshal.AllocHGlobal(4);
        try {
            if (GetTokenInformation(hToken, TokenElevationClass, elevBuf, 4, out len))
                info.IsElevated = Marshal.ReadInt32(elevBuf) != 0;
        } finally { Marshal.FreeHGlobal(elevBuf); }

        // 4. Integrity RID
        len = 0;
        GetTokenInformation(hToken, TokenIntegrityLevelClass, IntPtr.Zero, 0, out len);
        if (len > 0) {
            IntPtr buf = Marshal.AllocHGlobal(len);
            try {
                if (GetTokenInformation(hToken, TokenIntegrityLevelClass, buf, len, out len)) {
                    IntPtr pSid = Marshal.ReadIntPtr(buf);
                    if (pSid != IntPtr.Zero) {
                        IntPtr pCount = GetSidSubAuthorityCount(pSid);
                        if (pCount != IntPtr.Zero) {
                            byte count = Marshal.ReadByte(pCount);
                            if (count > 0) {
                                IntPtr pRid = GetSidSubAuthority(pSid, (uint)(count - 1));
                                if (pRid != IntPtr.Zero) info.IntegrityRid = unchecked((uint)Marshal.ReadInt32(pRid));
                            }
                        }
                    }
                }
            } finally { Marshal.FreeHGlobal(buf); }
        }

        return info;
    }

    public static TokenIdentityInfo InspectCurrentProcessToken() {
        IntPtr hToken = IntPtr.Zero;
        try {
            if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, out hToken)) return new TokenIdentityInfo();
            return InspectTokenHandle(hToken);
        } catch {
            return new TokenIdentityInfo();
        } finally {
            if (hToken != IntPtr.Zero) CloseHandle(hToken);
        }
    }

    // S08 cross-account UAC helper: resolves desktop shell user's %LOCALAPPDATA%\CSPPlus\runtime
    // so an elevated AdminB TrialMonitor can still read UserA's Loader startup receipt.
    public static bool TryResolveDesktopShellRuntimeDir(out string runtimeDir, out TokenIdentityInfo shellIdentity) {
        runtimeDir = null;
        shellIdentity = null;
        IntPtr hShellProc = IntPtr.Zero, hShellToken = IntPtr.Zero;
        try {
            IntPtr shellWnd = GetShellWindow();
            if (shellWnd == IntPtr.Zero) return false;
            uint shellPid;
            GetWindowThreadProcessId(shellWnd, out shellPid);
            if (shellPid == 0) return false;
            hShellProc = OpenProcess(PROCESS_QUERY_INFORMATION, false, shellPid);
            if (hShellProc == IntPtr.Zero) return false;
            if (!OpenProcessToken(hShellProc, TOKEN_QUERY | TOKEN_DUPLICATE, out hShellToken)) return false;
            shellIdentity = InspectTokenHandle(hShellToken);
            Guid localAppData = FOLDERID_LocalAppData;
            IntPtr pPath = IntPtr.Zero;
            int hr = SHGetKnownFolderPath(ref localAppData, 0, hShellToken, out pPath);
            if (hr == 0 && pPath != IntPtr.Zero) {
                try {
                    string baseDir = Marshal.PtrToStringUni(pPath);
                    if (!String.IsNullOrWhiteSpace(baseDir)) {
                        runtimeDir = Path.Combine(baseDir, "CSPPlus", "runtime");
                        return true;
                    }
                } finally {
                    Marshal.FreeCoTaskMem(pPath);
                }
            }
            return false;
        } catch {
            return false;
        } finally {
            if (hShellToken != IntPtr.Zero) CloseHandle(hShellToken);
            if (hShellProc != IntPtr.Zero) CloseHandle(hShellProc);
        }
    }

    public static bool TryLaunchNormalPrivilege(string exePath, out string error) {
        return TryLaunchNormalPrivilege(exePath, null, out error);
    }

    public static bool TryLaunchNormalPrivilege(string exePath, string arguments, out string error) {
        error = null;
        string workDir = Path.GetDirectoryName(exePath) ?? "";
        if (!Engine.IsAdministrator()) {
            try {
                var psi = new ProcessStartInfo(exePath) {
                    Arguments = arguments ?? "",
                    WorkingDirectory = workDir,
                    UseShellExecute = true
                };
                Process.Start(psi);
                return true;
            } catch (Exception ex) {
                error = ex.Message;
                return false;
            }
        }

        // Elevated installer: explicitly acquire desktop Shell's medium-integrity token instead of spawning elevated.
        IntPtr shellWnd = GetShellWindow();
        if (shellWnd == IntPtr.Zero) {
            error = "Desktop shell window unavailable for non-elevated launch.";
            return false;
        }
        uint shellPid;
        GetWindowThreadProcessId(shellWnd, out shellPid);
        if (shellPid == 0) {
            error = "Unable to resolve desktop shell process.";
            return false;
        }

        IntPtr hShellProc = IntPtr.Zero, hShellToken = IntPtr.Zero, hPrimaryToken = IntPtr.Zero, envBlock = IntPtr.Zero;
        try {
            hShellProc = OpenProcess(PROCESS_QUERY_INFORMATION, false, shellPid);
            if (hShellProc == IntPtr.Zero) { error = "OpenProcess(shell) failed: " + Marshal.GetLastWin32Error(); return false; }
            if (!OpenProcessToken(hShellProc, TOKEN_QUERY | TOKEN_DUPLICATE, out hShellToken)) { error = "OpenProcessToken(shell) failed: " + Marshal.GetLastWin32Error(); return false; }

            // S08: Refuse to spawn if desktop shell itself is elevated (e.g., built-in Administrator with UAC off).
            TokenIdentityInfo shellInfo = InspectTokenHandle(hShellToken);
            string integrityErr;
            if (!ValidateDeElevatedToken(shellInfo.IntegrityRid, out integrityErr)) {
                error = integrityErr;
                return false;
            }

            uint access = TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY | TOKEN_DUPLICATE | TOKEN_ADJUST_DEFAULT | TOKEN_ADJUST_SESSIONID;
            if (!DuplicateTokenEx(hShellToken, access, IntPtr.Zero, SecurityImpersonation, TokenPrimary, out hPrimaryToken)) {
                error = "DuplicateTokenEx failed: " + Marshal.GetLastWin32Error();
                return false;
            }

            // Build desktop user's own environment block so cross-account UAC launches with desktop user's %LOCALAPPDATA%.
            uint creationFlags = 0;
            uint logonFlags = 0;
            if (CreateEnvironmentBlock(out envBlock, hPrimaryToken, false) && envBlock != IntPtr.Zero) {
                creationFlags |= CREATE_UNICODE_ENVIRONMENT;
            } else {
                envBlock = IntPtr.Zero;
                logonFlags = LOGON_WITH_PROFILE;
            }

            var si = new STARTUPINFO { cb = Marshal.SizeOf(typeof(STARTUPINFO)) };
            PROCESS_INFORMATION pi;
            string cmdLine = TrialMonitor.QuoteArgument(exePath);
            if (!String.IsNullOrWhiteSpace(arguments)) cmdLine += " " + arguments;
            if (!CreateProcessWithTokenW(hPrimaryToken, logonFlags, exePath, cmdLine, creationFlags, envBlock, workDir, ref si, out pi)) {
                error = "CreateProcessWithTokenW failed: " + Marshal.GetLastWin32Error();
                return false;
            }
            if (pi.hThread != IntPtr.Zero) CloseHandle(pi.hThread);
            if (pi.hProcess != IntPtr.Zero) CloseHandle(pi.hProcess);
            return true;
        } catch (Exception ex) {
            error = ex.Message;
            return false;
        } finally {
            if (envBlock != IntPtr.Zero) DestroyEnvironmentBlock(envBlock);
            if (hPrimaryToken != IntPtr.Zero) CloseHandle(hPrimaryToken);
            if (hShellToken != IntPtr.Zero) CloseHandle(hShellToken);
            if (hShellProc != IntPtr.Zero) CloseHandle(hShellProc);
        }
    }
}

public sealed class SetupForm : SetupWindow {
    enum BadgeKind {
        Pending,
        Checking,
        Supported,
        Unsupported,
        CheckIncomplete
    }

    enum FooterStateKind {
        Ready,
        Searching,
        SearchDone,
        SearchIncomplete,
        Installing,
        Uninstalling,
        Reporting,
        Checking,
        CheckingUpdate,
        DownloadingUpdate,
        InstallDone,
        OpDone,
        OpIncomplete
    }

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
    readonly SetupButton search, browse, logs, updateBtn, about;
    readonly SetupPillProgress progress;
    Icon ownedIcon;
    Image ownedLogo;
    Font titleFont, boldFont, smallFont;
    int cachedFontsDpi = -1;
    int dockDividerX = -1, dockDividerTop, dockDividerBottom;
    BadgeKind badgeKind = BadgeKind.Pending;
    FooterStateKind footerState = FooterStateKind.Ready;
    bool showingWelcomeText = true;
    bool showingSearchResult;
    int lastSearchCount;
    bool lastSearchLimited;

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
        ownedLogo = brand.LoadLogoBitmap(128) ?? (ownedIcon != null ? ownedIcon.ToBitmap() : null);
        if (ownedLogo != null) logo.Image = ownedLogo;

        titleLabel = new Label { Text = brand.ProductName, ForeColor = Palette.Text, BackColor = Palette.Window, UseMnemonic = false };
        subtitleLabel = new Label {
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

        // Card 1: Target Host Card (grouped card + capsule selector & status pill)
        location = new SetupGroup(Palette, "", SetupIcon.Folder);
        supportPill = new SetupStatusPill(Palette);
        location.HeaderRightControl = supportPill;

        path = new SetupPathBox(Palette);
        if (!String.IsNullOrWhiteSpace(initialTarget)) path.Text = initialTarget;
        path.TextChanged += (s, e) => {
            if (!OperationBusy) SetBadge(BadgeKind.Pending);
        };

        search = new SetupButton(Palette) {
            Variant = SetupButtonVariant.ChipPill,
            VectorIcon = SetupIcon.Search
        };
        browse = new SetupButton(Palette) {
            Variant = SetupButtonVariant.ChipPill,
            VectorIcon = SetupIcon.Folder
        };
        search.Click += async (s, e) => await SearchAsync();
        browse.Click += (s, e) => Browse();

        pathHint = new Label {
            ForeColor = Palette.Muted,
            BackColor = Palette.Content,
            UseMnemonic = false
        };
        location.Controls.AddRange(new Control[] { supportPill, path, pathHint, search, browse });

        // Card 2: Activity Log Card + integrated status/progress footer row
        messages = new SetupGroup(Palette, "", SetupIcon.MenuLines);
        logs = new SetupButton(Palette) {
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

        state = new Label {
            ForeColor = Palette.Muted,
            BackColor = Palette.Content,
            UseMnemonic = false
        };
        progress = new SetupPillProgress(Palette) { Visible = false };
        messages.Controls.AddRange(new Control[] { logs, status, state, progress });

        // Bottom Action Dock (left icon utilities | right full-pill CTAs)
        installBtn = new SetupButton(Palette) {
            Variant = SetupButtonVariant.PrimaryPill
        };
        checkBtn = new SetupButton(Palette) {
            Variant = SetupButtonVariant.SecondaryPill
        };
        uninstallBtn = new SetupButton(Palette) {
            Variant = SetupButtonVariant.GhostTool,
            VectorIcon = SetupIcon.Reset,
            DangerAccent = true
        };
        reportBtn = new SetupButton(Palette) {
            Variant = SetupButtonVariant.GhostTool,
            VectorIcon = SetupIcon.Wrench
        };
        updateBtn = new SetupButton(Palette) {
            Variant = SetupButtonVariant.GhostTool,
            VectorIcon = SetupIcon.Refresh
        };
        about = new SetupButton(Palette) {
            Variant = SetupButtonVariant.GhostTool,
            VectorIcon = SetupIcon.Info
        };

        installBtn.Click += async (s, e) => await RunAsync("install");
        checkBtn.Click += async (s, e) => await RunAsync("check");
        uninstallBtn.Click += async (s, e) => await RunAsync("uninstall");
        reportBtn.Click += async (s, e) => await RunAsync("report");
        updateBtn.Click += async (s, e) => await CheckUpdateAsync();
        about.Click += (s, e) => ShowAbout();

        actionButtons = new[] { installBtn, checkBtn, uninstallBtn, reportBtn };

        Controls.AddRange(new Control[] {
            logo, titleLabel, subtitleLabel, themeToggle,
            location, messages,
            uninstallBtn, reportBtn, updateBtn, about, checkBtn, installBtn
        });

        ApplyLanguageTexts();
        ApplyDpiLayout();
        UpdateChromeBounds();
        SetupLang.LanguageChanged += OnLanguageChanged;
        Shown += async (s, e) => { if (autoSearch) await SearchAsync(); };
    }

    string WelcomeText() {
        return SetupLang.T(
            "统一安装包内置清漆层核心组件（含笔刷优化、平滑滤镜与 V-HSV）。\r\n\r\n" +
            "安装或升级前请先保存作品并退出所选程序。\r\n点击“安装插件”将按单事务原子升级并自动清理旧版冗余组件，失败时自动恢复；个人设置、原始备份与日志完整保留。",
            "This unified installer bundles the core CSP Tool PLUS components (brush optimization, smooth filters, and V-HSV).\r\n\r\n" +
            "Please save your work and close the target application before installing or upgrading.\r\nClicking \"Install\" performs a single-transaction atomic upgrade that retires outdated files and rolls back on failure; your settings, original backups, and logs are preserved.");
    }

    string FormatSearchResultText(int count, bool limited) {
        string text = count == 0
            ? SetupLang.T(
                "未找到主程序。请浏览选择主程序 EXE，或直接输入完整路径。",
                "No host application was found automatically. Click \"Browse…\" to select the executable or enter the full path.")
            : SetupLang.F(
                "找到 {0} 个主程序路径，可在上方胶囊下拉菜单中选择。\r\n建议先点击“检查兼容性”确认是否支持，再安装插件。",
                "Found {0} host application path(s). Select one from the dropdown above.\r\nWe recommend clicking \"Check Compatibility\" before installing.",
                count);
        if (limited)
            text += SetupLang.T("\r\n已达到搜索范围；其他目录请手动选择。", "\r\nSearch limit reached; please browse manually for other locations.");
        return text;
    }

    void SetBadge(BadgeKind kind) {
        badgeKind = kind;
        switch (kind) {
            case BadgeKind.Checking:
                supportPill.SetState(SupportBadgeState.Busy, SetupLang.StatusChecking);
                break;
            case BadgeKind.Supported:
                supportPill.SetState(SupportBadgeState.Supported, SetupLang.StatusSupported);
                break;
            case BadgeKind.Unsupported:
                supportPill.SetState(SupportBadgeState.Unsupported, SetupLang.StatusUnsupported);
                break;
            case BadgeKind.CheckIncomplete:
                supportPill.SetState(SupportBadgeState.Neutral, SetupLang.StatusCheckIncomplete);
                break;
            default:
                supportPill.SetState(SupportBadgeState.Neutral, SetupLang.StatusPending);
                break;
        }
    }

    void SetFooterState(FooterStateKind kind) {
        footerState = kind;
        switch (kind) {
            case FooterStateKind.Searching: state.Text = SetupLang.T("正在自动查找主程序…", "Searching for host applications…"); break;
            case FooterStateKind.SearchDone: state.Text = SetupLang.T("查找完成", "Search complete"); break;
            case FooterStateKind.SearchIncomplete: state.Text = SetupLang.T("查找未完成", "Search incomplete"); break;
            case FooterStateKind.Installing: state.Text = SetupLang.T("正在备份并安装…", "Backing up and installing…"); break;
            case FooterStateKind.Uninstalling: state.Text = SetupLang.T("正在卸载并恢复…", "Uninstalling and restoring…"); break;
            case FooterStateKind.Reporting: state.Text = SetupLang.T("正在收集诊断…", "Collecting diagnostics…"); break;
            case FooterStateKind.Checking: state.Text = SetupLang.T("正在检查兼容性…", "Checking compatibility…"); break;
            case FooterStateKind.CheckingUpdate: state.Text = SetupLang.T("正在检查更新…", "Checking for updates…"); break;
            case FooterStateKind.DownloadingUpdate: state.Text = SetupLang.T("正在下载并校验更新…", "Downloading and verifying update…"); break;
            case FooterStateKind.InstallDone: state.Text = SetupLang.T("安装完成", "Installation complete"); break;
            case FooterStateKind.OpDone: state.Text = SetupLang.T("操作完成", "Operation complete"); break;
            case FooterStateKind.OpIncomplete: state.Text = SetupLang.T("操作未完成，请查看记录", "Operation incomplete; see log"); break;
            default: state.Text = SetupLang.T("就绪", "Ready"); break;
        }
    }

    void ApplyLanguageTexts() {
        subtitleLabel.Text = SetupLang.T(
            "清漆层  ·  " + brand.Version + "  ·  统一安装器（内置笔刷优化）",
            "Version " + brand.Version + "  ·  Unified Installer (Built-in Brush Optimization)");
        themeToggle.AccessibleName = SetupLang.T("深色模式切换", "Toggle dark mode");

        location.Text = SetupLang.T("目标主程序", "Target Application");
        SetBadge(badgeKind);
        path.AccessibleName = SetupLang.T("主程序路径", "Host executable path");
        search.Text = SetupLang.T("自动查找", "Auto Detect");
        browse.Text = SetupLang.T("浏览…", "Browse…");
        pathHint.Text = SetupLang.T(
            "支持单事务原子升级并清理旧组件，完整保留个人设置与原始备份",
            "Atomic single-transaction upgrade retiring old components while preserving settings & backups");

        messages.Text = SetupLang.T("操作记录", "Activity Log");
        logs.Text = SetupLang.T("报告目录", "Open Report");
        status.AccessibleName = SetupLang.T("操作记录", "Activity Log");
        if (showingWelcomeText) status.Text = WelcomeText();
        else if (showingSearchResult) status.Text = FormatSearchResultText(lastSearchCount, lastSearchLimited);
        SetFooterState(footerState);

        installBtn.Text = SetupLang.T("安装插件", "Install");
        checkBtn.Text = SetupLang.T("检查兼容性", "Check Compatibility");
        uninstallBtn.Text = SetupLang.T("卸载", "Uninstall");
        reportBtn.Text = SetupLang.T("诊断", "Diagnostics");
        updateBtn.Text = SetupLang.T("更新", "Update");
        about.Text = SetupLang.T("关于", "About");
        RefreshChromeLanguage();
    }

    void ApplyLanguageLive() {
        if (IsDisposed) return;
        ApplyLanguageTexts();
        ApplyDpiLayout();
        UpdateChromeBounds();
        Invalidate(true);
    }

    void OnLanguageChanged(object sender, EventArgs e) {
        if (IsDisposed) return;
        if (IsHandleCreated && InvokeRequired) {
            try { BeginInvoke((Action)ApplyLanguageLive); } catch { }
        } else {
            ApplyLanguageLive();
        }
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
        updateBtn.SetPalette(Palette);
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
            Font oldTitle = null, oldBold = null, oldSmall = null;
            if (cachedFontsDpi != CurrentDpi || titleFont == null || boldFont == null || smallFont == null) {
                oldTitle = titleFont;
                oldBold = boldFont;
                oldSmall = smallFont;
                titleFont = MakeFont(15.5f, FontStyle.Bold);
                boldFont = MakeFont(9.5f, FontStyle.Bold);
                smallFont = MakeFont(8.5f, FontStyle.Regular);
                cachedFontsDpi = CurrentDpi;
            }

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
            updateBtn.UpdateDpi(CurrentDpi, smallFont);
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
            var updSz = updateBtn.MeasureIdealSize(CurrentDpi, 62, compactH ? 26 : 30);
            var abtSz = about.MeasureIdealSize(CurrentDpi, 56, compactH ? 26 : 30);
            int toolH = Math.Max(Math.Max(unSz.Height, repSz.Height), Math.Max(updSz.Height, abtSz.Height));
            int toolGap = S(2);
            int leftToolsW = unSz.Width + toolGap + repSz.Width + toolGap + updSz.Width + toolGap + abtSz.Width;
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

            int desiredContentW = Math.Max(S(596), Math.Max(dockSingleRowMinW, headerMinW));
            int totalW = Math.Min(maxWinW, desiredContentW + padOuter * 2);
            int contentW = Math.Max(S(320), totalW - padOuter * 2);

            // 1. Brand strip (Logo + Title/Subtitle + Moon/Sun Dark Toggle)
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

            // 2. Card 1: Target Host Card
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

            // 4. Card 2: Activity Log Card + embedded status/progress footer row
            int msgHdrH = messages.TitleHeight;
            var logsSz = logs.MeasureIdealSize(CurrentDpi, 76, 22);
            int logsH = Math.Min(logsSz.Height, Math.Max(S(22), msgHdrH - S(6)));
            int logsW = Math.Min(logsSz.Width, Math.Max(S(64), contentW - messages.HeaderTitleRight - S(18)));
            logs.SetBounds(contentW - padCard - logsW, (msgHdrH - logsH) / 2, logsW, logsH);

            int stateLineH = Math.Max(DpiSupport.MeasureSingleLine("Operation complete, see log 操作完成Ag", smallFont).Height + S(2), S(16));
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

            // 5. Place Bottom Action Dock
            if (singleRowDock) {
                int toolY = y + (dockH - toolH) / 2;
                int pillY = y + (dockH - pillH) / 2;
                int tx = padOuter;
                uninstallBtn.SetBounds(tx, toolY, unSz.Width, toolH); tx += unSz.Width + toolGap;
                reportBtn.SetBounds(tx, toolY, repSz.Width, toolH); tx += repSz.Width + toolGap;
                updateBtn.SetBounds(tx, toolY, updSz.Width, toolH); tx += updSz.Width + toolGap;
                about.SetBounds(tx, toolY, abtSz.Width, toolH);

                int instX = padOuter + contentW - installSz.Width;
                int chkX = instX - S(10) - checkSz.Width;
                checkBtn.SetBounds(chkX, pillY, checkSz.Width, pillH);
                installBtn.SetBounds(instX, pillY, installSz.Width, pillH);

                dockDividerX = Math.Min(chkX - S(14), Math.Max(about.Right + S(10), (about.Right + chkX) / 2));
                dockDividerTop = y + S(5);
                dockDividerBottom = y + dockH - S(5);
            } else {
                dockDividerX = -1;
                int tx = padOuter;
                uninstallBtn.SetBounds(tx, y, unSz.Width, toolH); tx += unSz.Width + toolGap;
                reportBtn.SetBounds(tx, y, repSz.Width, toolH); tx += repSz.Width + toolGap;
                updateBtn.SetBounds(tx, y, updSz.Width, toolH); tx += updSz.Width + toolGap;
                about.SetBounds(tx, y, abtSz.Width, toolH);

                int pillY = y + toolH + S(8);
                int instX = padOuter + contentW - installSz.Width;
                int chkX = instX - S(10) - checkSz.Width;
                checkBtn.SetBounds(chkX, pillY, checkSz.Width, pillH);
                installBtn.SetBounds(instX, pillY, installSz.Width, pillH);
            }

            ClientSize = new Size(totalW, y + dockH + bottomPad);
            UpdateStatusScrollBars();

            if (oldTitle != null && !ReferenceEquals(oldTitle, titleFont) && !ReferenceEquals(oldTitle, titleLabel.Font)) oldTitle.Dispose();
            if (oldBold != null && !ReferenceEquals(oldBold, boldFont) && !ReferenceEquals(oldBold, installBtn.Font)) oldBold.Dispose();
            if (oldSmall != null && !ReferenceEquals(oldSmall, smallFont) && !ReferenceEquals(oldSmall, subtitleLabel.Font)) oldSmall.Dispose();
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

    bool Begin(FooterStateKind kind) {
        if (OperationBusy) return false;
        OperationBusy = true;
        SetFooterState(kind);
        progress.Visible = true;
        progress.Running = true;
        path.Enabled = false; browse.Enabled = false; search.Enabled = false; updateBtn.Enabled = false; about.Enabled = false; logs.Enabled = false;
        themeToggle.Enabled = false;
        CloseButton.Enabled = false;
        MinimizeButton.Enabled = false;
        foreach (var b in actionButtons) b.Enabled = false;
        UseWaitCursor = true;
        return true;
    }

    void End(FooterStateKind kind) {
        OperationBusy = false;
        SetFooterState(kind);
        progress.Running = false;
        progress.Visible = false;
        path.Enabled = true; browse.Enabled = true; search.Enabled = true; updateBtn.Enabled = true; about.Enabled = true;
        themeToggle.Enabled = true;
        CloseButton.Enabled = true;
        MinimizeButton.Enabled = true;
        foreach (var b in actionButtons) b.Enabled = true;
        logs.Enabled = !String.IsNullOrEmpty(service.LastReport) && Directory.Exists(service.LastReport);
        UseWaitCursor = false;
    }

    public async Task SearchAsync() {
        if (!Begin(FooterStateKind.Searching)) return;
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
            SetBadge(BadgeKind.Pending);
            showingWelcomeText = false;
            showingSearchResult = true;
            lastSearchCount = path.Items.Count;
            lastSearchLimited = found.SearchLimited;
            status.Text = FormatSearchResultText(lastSearchCount, lastSearchLimited);
            End(FooterStateKind.SearchDone);
        } catch (Exception e) {
            showingWelcomeText = false;
            showingSearchResult = false;
            status.Text = SetupLang.T("自动查找未完成，可手动选择 EXE。\r\n", "Auto-detection did not complete. Please select the executable manually.\r\n") + e.Message;
            End(FooterStateKind.SearchIncomplete);
        }
    }

    bool TryPromptElevation(string selected) {
#if TEST
        return false;
#else
        string root;
        try { root = Engine.Root(selected); } catch { return false; }
        string writeErr;
        WriteAccessState access = Engine.CheckDirectoryWriteAccess(root, out writeErr);
        if (access == WriteAccessState.Writable) return false;
        if (access == WriteAccessState.UnknownError) {
            showingWelcomeText = false;
            showingSearchResult = false;
            status.Text = SetupLang.F(
                "无法写入目标目录（未修改任何文件）：{0}\r\n{1}",
                "Unable to write to the target directory (no files were modified): {0}\r\n{1}",
                root, writeErr ?? "");
            return true;
        }
        if (Engine.IsAdministrator()) return false;
        using (var dialog = new SetupTextDialog(
            Palette,
            brand.ProductName + " · " + SetupLang.T("需要管理员权限", "Administrator Privileges Required"),
            SetupLang.F(
                "目标目录受系统保护（无写入权限）：\r\n{0}\r\n\r\n是否以管理员身份重新启动安装器，并自动定位此主程序？",
                "The target directory is protected by Windows (no write permission):\r\n{0}\r\n\r\nRestart this installer as Administrator with the same target selected?",
                root),
            true)) {
            if (dialog.ShowDialog(this) != DialogResult.OK) {
                showingWelcomeText = false;
                showingSearchResult = false;
                status.Text = SetupLang.T(
                    "目标目录需要管理员权限，已取消操作，未修改任何文件。",
                    "Administrator privileges are required for the target directory. Operation canceled; no files were modified.");
                return true;
            }
        }
        try {
            var psi = new ProcessStartInfo(Assembly.GetExecutingAssembly().Location,
                "--lang " + SetupLang.Code + " --gui-target " + TrialMonitor.QuoteArgument(selected)) {
                UseShellExecute = true,
                Verb = "runas"
            };
            Process.Start(psi);
            Close();
            return true;
        } catch (System.ComponentModel.Win32Exception ex) {
            showingWelcomeText = false;
            showingSearchResult = false;
            if (ex.NativeErrorCode == 1223)
                status.Text = SetupLang.T(
                    "已取消管理员授权（UAC），未修改任何文件。",
                    "Administrator elevation (UAC) was canceled. No files were modified.");
            else
                status.Text = SetupLang.F(
                    "无法以管理员身份重启安装器：{0}\r\n请关闭后右键选择“以管理员身份运行”。",
                    "Failed to restart as Administrator: {0}\r\nPlease close this window, right-click the installer, and choose \"Run as administrator\".",
                    ex.Message);
            return true;
        } catch (Exception ex) {
            showingWelcomeText = false;
            showingSearchResult = false;
            status.Text = SetupLang.F(
                "无法以管理员身份重启安装器：{0}\r\n请关闭后右键选择“以管理员身份运行”。",
                "Failed to restart as Administrator: {0}\r\nPlease close this window, right-click the installer, and choose \"Run as administrator\".",
                ex.Message);
            return true;
        }
#endif
    }

    static BadgeKind BadgeFromSupportState(HostSupportState state, string msg) {
        if (state == HostSupportState.Supported) return BadgeKind.Supported;
        if (state == HostSupportState.Unsupported) return BadgeKind.Unsupported;
        if (state == HostSupportState.InvalidHost) return BadgeKind.CheckIncomplete;
        if (String.IsNullOrEmpty(msg)) return BadgeKind.CheckIncomplete;
        if (msg.Contains(SetupLang.CheckUnsupportedZh) || msg.Contains(SetupLang.CheckUnsupportedEn) ||
            msg.Contains("不支持当前主程序") || msg.Contains("not supported"))
            return BadgeKind.Unsupported;
        if (msg.Contains(SetupLang.CheckSupportedZh) || msg.Contains(SetupLang.CheckSupportedEn) ||
            msg.Contains("支持当前主程序") || msg.Contains("is supported"))
            return BadgeKind.Supported;
        return BadgeKind.CheckIncomplete;
    }

    bool ConfirmExperimentalTrialInstall(string selected) {
#if TEST
        return TestUnsupportedTrialConfirm != null && TestUnsupportedTrialConfirm(selected);
#else
        int fileCount = Engine.Names != null ? Engine.Names.Length : 41;
        using (var dialog = new SetupTextDialog(
            Palette,
            brand.ProductName + " · " + SetupLang.T("不支持当前主程序", "Unsupported Host Application"),
            SetupLang.F(
                "当前选择的主程序不在支持范围内：\r\n{0}\r\n\r\n默认已拦截写入，未修改任何文件（原有插件与配置均保持不变）。\r\n\r\n如仍需执行实验性试装，将向目标目录写入 {1} 个受管组件与配置并自动保留备份；宿主启动时将安全拒绝并在退出后自动恢复。是否继续实验性试装？",
                "The selected host executable is NOT supported:\r\n{0}\r\n\r\nInstallation was blocked by default; no files were modified (existing plugins and settings were untouched).\r\n\r\nAn experimental trial install would write {1} managed files with full backups and auto-restore after exit. Proceed with experimental trial install?",
                selected, fileCount),
            true,
            SetupLang.T("实验性试装", "Trial Install"),
            SetupLang.CancelLabel,
            false))
            return dialog.ShowDialog(this) == DialogResult.OK;
#endif
    }

    public async Task RunAsync(string mode) {
        if (OperationBusy) return;
        if (String.IsNullOrWhiteSpace(path.Text)) {
            showingWelcomeText = false;
            showingSearchResult = false;
            status.Text = SetupLang.T("请先选择主程序或输入完整路径。", "Please select a host application or enter its full path first.");
            path.Focus();
            return;
        }
        // I08: Normalize executable path ONCE at entry and reuse consistently for install, remember, and launch.
        string selected;
        try {
            selected = Engine.NormalizeExecutable(path.Text);
        } catch (Exception normEx) {
            showingWelcomeText = false;
            showingSearchResult = false;
            status.Text = normEx.Message;
            path.Focus();
            return;
        }
        if (path.Text != selected) path.Text = selected;

        if ((mode == "install" || mode == "uninstall") && TryPromptElevation(selected)) return;
        if (mode == "uninstall" && !ConfirmUninstall()) return;
        if (mode == "check") SetBadge(BadgeKind.Checking);
        FooterStateKind busyState = mode == "install" ? FooterStateKind.Installing
            : mode == "uninstall" ? FooterStateKind.Uninstalling
            : mode == "report" ? FooterStateKind.Reporting
            : FooterStateKind.Checking;
        if (!Begin(busyState)) return;
        try {
            var result = await Task.Run(() => service.Run(mode, selected, false));
            string canonicalTarget = !String.IsNullOrWhiteSpace(result.NormalizedTarget) ? result.NormalizedTarget : selected;

            // I03: Blocked unsupported host — keep badge Unsupported and offer explicit opt-in experimental trial.
            if (mode == "install" && result.Outcome == DeploymentOutcome.BlockedUnsupported) {
                SetBadge(BadgeKind.Unsupported);
                showingWelcomeText = false;
                showingSearchResult = false;
                status.Text = result.Message ?? "";
                ApplyDpiLayout();
                End(FooterStateKind.OpIncomplete);
                if (!ConfirmExperimentalTrialInstall(canonicalTarget)) return;
                if (!Begin(FooterStateKind.Installing)) return;
                result = await Task.Run(() => service.Run("install", canonicalTarget, true));
                canonicalTarget = !String.IsNullOrWhiteSpace(result.NormalizedTarget) ? result.NormalizedTarget : canonicalTarget;
            }

            string msg = result.Message ?? "";
            showingWelcomeText = false;
            showingSearchResult = false;
            status.Text = msg;
            if (mode == "check") {
                SetBadge(BadgeFromSupportState(result.SupportState, msg));
                ApplyDpiLayout();
            } else if (mode == "install" && result.Code == 0) {
                // I03: NEVER mark an unsupported host as green Supported after experimental trial install!
                if (result.SupportState == HostSupportState.Unsupported || result.Outcome == DeploymentOutcome.TrialInstalled)
                    SetBadge(BadgeKind.Unsupported);
                else
                    SetBadge(BadgeKind.Supported);
                ApplyDpiLayout();
            }
            if (result.Code == 0) service.Remember(canonicalTarget);
            End(result.Code == 0
                ? (mode == "install" ? FooterStateKind.InstallDone : FooterStateKind.OpDone)
                : FooterStateKind.OpIncomplete);
            if (mode == "install" && result.Code == 0 &&
                result.SupportState != HostSupportState.Unsupported &&
                result.Outcome != DeploymentOutcome.TrialInstalled) {
                PromptLaunchInstalledHost(canonicalTarget);
            } else if (mode == "check" && result.Code == 0 && result.PendingActionRequired) {
                await PromptPendingVerificationRecoveryAsync(canonicalTarget, result);
            }
        } catch (Exception e) {
            showingWelcomeText = false;
            showingSearchResult = false;
            status.Text = SetupLang.T("操作未完成：", "Operation failed: ") + e.Message;
            if (mode == "check") SetBadge(BadgeKind.CheckIncomplete);
            End(FooterStateKind.OpIncomplete);
        }
    }

    async Task PromptPendingVerificationRecoveryAsync(string selected, SetupActionResult checkResult) {
#if TEST
        await Task.CompletedTask;
        return;
#else
        if (String.IsNullOrWhiteSpace(selected) || checkResult == null) return;
        string notice = !String.IsNullOrWhiteSpace(checkResult.TrialNotice)
            ? checkResult.TrialNotice
            : SetupLang.T("检测到上次安装的后台验证尚未完成或已过期。", "Previous installation verification is still pending or expired.");
        string modeToRun = null;
        using (var resumeDialog = new SetupTextDialog(
            Palette,
            brand.ProductName + " · " + SetupLang.T("未完成的启动验证", "Unfinished Startup Verification"),
            notice + SetupLang.T(
                "\r\n\r\n是否立即重新启动 2 小时后台监测以完成验证？\r\n（点击“否”可进一步选择直接保留当前安装或卸载还原。）",
                "\r\n\r\nRestart the 2-hour background verification monitor now?\r\n(Click \"No\" to choose between keeping the current installation or restoring/uninstalling.)"),
            true,
            SetupLang.T("恢复监测", "Resume Monitor"),
            SetupLang.T("保留 / 还原…", "Keep / Restore…"),
            true)) {
            if (resumeDialog.ShowDialog(this) == DialogResult.OK) {
                modeToRun = "resume-monitor";
            } else {
                using (var keepOrRestore = new SetupTextDialog(
                    Palette,
                    brand.ProductName + " · " + SetupLang.T("保留或还原当前安装", "Keep or Restore Installation"),
                    SetupLang.T(
                        "请选择如何处理当前待验证安装：\r\n• 保留安装：确认保留现有文件并结束待验证提示（后续仍可随时卸载）。\r\n• 取消：暂不改动，您可随后点击主界面“卸载”按钮恢复安装前状态。",
                        "Choose how to handle this pending installation:\r\n• Keep Install: confirm current files and clear the pending prompt (you can still uninstall anytime).\r\n• Cancel: leave unchanged for now, or click \"Uninstall\" on the main window to restore."),
                    true,
                    SetupLang.T("确认保留", "Confirm & Keep"),
                    SetupLang.CancelLabel,
                    false)) {
                    if (keepOrRestore.ShowDialog(this) == DialogResult.OK) {
                        modeToRun = "confirm-keep";
                    }
                }
            }
        }
        if (String.IsNullOrEmpty(modeToRun)) return;
        if (TryPromptElevation(selected)) return;
        if (!Begin(FooterStateKind.Checking)) return;
        try {
            var recRes = await Task.Run(() => service.Run(modeToRun, selected, false));
            status.Text = recRes.Message ?? "";
            End(recRes.Code == 0 ? FooterStateKind.OpDone : FooterStateKind.OpIncomplete);
        } catch (Exception ex) {
            status.Text = SetupLang.T("操作未完成：", "Operation failed: ") + ex.Message;
            End(FooterStateKind.OpIncomplete);
        }
#endif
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
        using (var dialog = new SetupTextDialog(
            Palette,
            brand.ProductName + " · " + SetupLang.T("安装完成", "Installation Complete"),
            SetupLang.F(
                "插件已安装成功！\r\n\r\n是否立即启动以下软件？\r\n{0}\r\n\r\n选择“是”将以普通用户权限启动软件并自动关闭此安装器。",
                "Installation completed successfully!\r\n\r\nLaunch the application now?\r\n{0}\r\n\r\nChoosing \"Yes\" will launch the application with standard user privileges and close this installer.",
                selected),
            true, SetupLang.YesLabel, SetupLang.NoLabel, true)) {
            if (dialog.ShowDialog(this) != DialogResult.OK) return;
        }
        string launchErr;
        if (HostLauncher.TryLaunchNormalPrivilege(selected, out launchErr)) {
            Close();
        } else {
            showingWelcomeText = false;
            showingSearchResult = false;
            status.Text = SetupLang.F(
                "插件已安装成功。为避免绘画软件继承管理员权限，未能自动以普通权限启动（{0}）；请关闭安装器后手动从桌面或开始菜单正常启动软件。",
                "Installed successfully. To prevent launching the host with elevated administrator privileges, automatic normal-privilege launch was unavailable ({0}); please close this installer and launch the application normally from the Start menu or desktop.",
                launchErr ?? "");
        }
#endif
    }

    bool ConfirmUninstall() {
        using (var dialog = new SetupTextDialog(
            Palette,
            brand.ProductName + " · " + SetupLang.T("卸载确认", "Confirm Uninstall"),
            SetupLang.T(
                "确定要卸载并恢复安装前的插件文件与配置吗？\r\n\r\n您的个人设置、历史备份及运行日志均会完整保留。",
                "Uninstall and restore the pre-install plugin files and configuration?\r\n\r\nYour personal settings, backups, and runtime logs will be preserved."),
            true))
            return dialog.ShowDialog(this) == DialogResult.OK;
    }

    void Browse() {
        if (OperationBusy) return;
        using (var dialog = new OpenFileDialog {
            Filter = SetupLang.T("可执行程序 (*.exe)|*.exe|所有文件 (*.*)|*.*", "Executable Files (*.exe)|*.exe|All Files (*.*)|*.*"),
            Title = SetupLang.T("选择主程序（文件名不限）", "Select Host Executable"),
            CheckFileExists = true
        })
            if (dialog.ShowDialog(this) == DialogResult.OK) { path.Text = dialog.FileName; service.Remember(dialog.FileName); }
    }

    void OpenReport() {
        if (OperationBusy) return;
        try {
            string report = service.LastReport;
            if (!String.IsNullOrEmpty(report) && Directory.Exists(report))
                Process.Start(new ProcessStartInfo(report) { UseShellExecute = true });
        } catch (Exception e) {
            showingWelcomeText = false;
            showingSearchResult = false;
            status.Text = SetupLang.T("无法打开报告目录：", "Unable to open report folder: ") + e.Message;
        }
    }

    string FormatAboutTitle() {
        return brand.ProductName + " · " + SetupLang.T("关于", "About");
    }

    string FormatAboutContent() {
        return SetupLang.IsEnglish
            ? brand.ProductName + "\r\nVersion " + brand.Version + " (Unified Installer · Built-in Brush Optimization)\r\n\r\n" + SetupBrand.Notices(AppLanguage.En)
            : brand.ProductName + "\r\n清漆层 " + brand.Version + "（统一安装器 · 内置笔刷优化）\r\n\r\n" + SetupBrand.Notices(AppLanguage.ZhCN);
    }

    void ShowAbout() {
        using (var dialog = SetupTextDialog.CreateAbout(Palette, FormatAboutTitle, FormatAboutContent))
            dialog.ShowDialog(this);
    }

    static void OpenReleasePageSafe(string url) {
        string target = UpdateChecker.IsAllowedReleasePageUrl(url) ? url : UpdateChecker.ReleasesUrl;
        try {
            Process.Start(new ProcessStartInfo(target) { UseShellExecute = true });
        } catch { }
    }

    public async Task CheckUpdateAsync() {
        if (!Begin(FooterStateKind.CheckingUpdate)) return;
        string selectedPath = path.Text;
        UpdateCheckResult res = null;
        try {
            res = await Task.Run(() => {
                string hostSha = null;
                try {
                    if (!String.IsNullOrWhiteSpace(selectedPath)) {
                        string norm = Engine.NormalizeExecutable(selectedPath);
                        if (File.Exists(norm)) hostSha = Engine.HashFile(norm);
                    }
                } catch { }
                return UpdateChecker.CheckForUpdates(brand.Version, hostSha);
            });
            showingWelcomeText = false;
            showingSearchResult = false;
            status.Text = UpdateChecker.FormatCheckSummary(res);
            End(res.Status == UpdateCheckStatus.Failed ? FooterStateKind.OpIncomplete : FooterStateKind.OpDone);
        } catch (Exception ex) {
            showingWelcomeText = false;
            showingSearchResult = false;
            status.Text = SetupLang.T("检查更新未完成：", "Update check failed: ") + ex.Message;
            End(FooterStateKind.OpIncomplete);
            return;
        }
#if !TEST
        if (res == null) return;
        if (res.Status == UpdateCheckStatus.UpdateAvailable && res.Manifest != null) {
            bool downloadNow = false;
            string body = UpdateChecker.FormatCheckSummary(res) + "\r\n\r\n" +
                SetupLang.T(
                    "点击“下载并启动新版”将从官方发布源下载新安装器并校验 SHA-256 哈希；校验通过后将启动新版安装器并关闭当前窗口。",
                    "Clicking \"Download & Launch\" downloads the new installer from the official release, verifies its SHA-256 hash, then launches it and closes this window.");
            using (var dlg = SetupTextDialog.CreateUpdatePrompt(
                Palette,
                brand.ProductName + " · " + SetupLang.T("发现新版本", "Update Available"),
                body,
                true,
                SetupLang.T("下载并启动新版", "Download & Launch"),
                SetupLang.CancelLabel,
                SetupLang.T("打开发布页", "Release Page"),
                () => OpenReleasePageSafe(res.ReleasePageUrl))) {
                downloadNow = dlg.ShowDialog(this) == DialogResult.OK;
            }
            if (downloadNow) {
                await DownloadAndLaunchUpdateAsync(res, selectedPath);
            }
        } else if (res.Status == UpdateCheckStatus.Failed) {
            using (var dlg = SetupTextDialog.CreateUpdatePrompt(
                Palette,
                brand.ProductName + " · " + SetupLang.T("检查更新失败", "Update Check Failed"),
                UpdateChecker.FormatCheckSummary(res),
                false,
                SetupLang.OkLabel,
                null,
                SetupLang.T("打开发布页", "Release Page"),
                () => OpenReleasePageSafe(res.ReleasePageUrl))) {
                dlg.ShowDialog(this);
            }
        }
#endif
    }

    async Task DownloadAndLaunchUpdateAsync(UpdateCheckResult res, string selectedPath) {
        if (res == null || res.Manifest == null) return;
        if (!Begin(FooterStateKind.DownloadingUpdate)) return;
        string downloadedPath = null;
        try {
            string destDir = Path.Combine(Path.GetTempPath(), "CSPToolPLUS-Update");
            downloadedPath = await Task.Run(() =>
                UpdateChecker.DownloadAndVerifyInstaller(res.Manifest, destDir, (done, total) => {
                    if (total <= 0) return;
                    int pct = (int)Math.Min(100L, (done * 100L) / total);
                    try {
                        if (IsHandleCreated && !IsDisposed) {
                            BeginInvoke((Action)(() => {
                                if (!IsDisposed)
                                    state.Text = SetupLang.F("正在下载更新… {0}%", "Downloading update… {0}%", pct);
                            }));
                        }
                    } catch { }
                }));
            showingWelcomeText = false;
            showingSearchResult = false;
            status.Text = SetupLang.F(
                "新版本下载并校验 SHA-256 成功：\r\n{0}\r\n正在启动新版安装器…",
                "Downloaded and verified SHA-256:\r\n{0}\r\nLaunching the updated installer…",
                downloadedPath);
            End(FooterStateKind.OpDone);
        } catch (Exception ex) {
            showingWelcomeText = false;
            showingSearchResult = false;
            status.Text = SetupLang.F(
                "下载或校验新版本失败：{0}\r\n您可在浏览器中手动打开发布页下载：{1}",
                "Failed to download or verify the update: {0}\r\nYou can download it manually from: {1}",
                ex.Message, res.ReleasePageUrl);
            End(FooterStateKind.OpIncomplete);
#if !TEST
            using (var dlg = SetupTextDialog.CreateUpdatePrompt(
                Palette,
                brand.ProductName + " · " + SetupLang.T("更新下载失败", "Update Download Failed"),
                status.Text,
                false,
                SetupLang.OkLabel,
                null,
                SetupLang.T("打开发布页", "Release Page"),
                () => OpenReleasePageSafe(res.ReleasePageUrl))) {
                dlg.ShowDialog(this);
            }
#endif
            return;
        }
#if !TEST
        string args = "--lang " + SetupLang.Code;
        if (!String.IsNullOrWhiteSpace(selectedPath) && File.Exists(selectedPath))
            args += " --gui-target " + TrialMonitor.QuoteArgument(selectedPath);
        string launchErr;
        if (HostLauncher.TryLaunchNormalPrivilege(downloadedPath, args, out launchErr)) {
            Close();
        } else {
            status.Text = SetupLang.F(
                "新版本已下载并校验通过：\r\n{0}\r\n未能自动启动（{1}），请手动双击运行该安装器。",
                "Updated installer downloaded and verified:\r\n{0}\r\nAutomatic launch was unavailable ({1}); please launch it manually.",
                downloadedPath, launchErr ?? "");
        }
#endif
    }

    protected override void Dispose(bool disposing) {
        if (disposing) {
            SetupLang.LanguageChanged -= OnLanguageChanged;
        }
        base.Dispose(disposing);
        if (disposing) {
            if (ownedLogo != null) { ownedLogo.Dispose(); ownedLogo = null; }
            if (ownedIcon != null) { ownedIcon.Dispose(); ownedIcon = null; }
            if (titleFont != null) { titleFont.Dispose(); titleFont = null; }
            if (boldFont != null) { boldFont.Dispose(); boldFont = null; }
            if (smallFont != null) { smallFont.Dispose(); smallFont = null; }
        }
    }

#if TEST
    public string SelectedPath { get { return path.Text; } set { path.Text = value; } }
    public string StatusText { get { return status.Text; } }
    public string SubtitleText { get { return subtitleLabel.Text; } }
    public string LocationTitle { get { return location.Text; } }
    public string MessagesTitle { get { return messages.Text; } }
    public string InstallButtonText { get { return installBtn.Text; } }
    public string CheckButtonText { get { return checkBtn.Text; } }
    public string UninstallButtonText { get { return uninstallBtn.Text; } }
    public string ReportButtonText { get { return reportBtn.Text; } }
    public string UpdateButtonText { get { return updateBtn.Text; } }
    public string AboutButtonText { get { return about.Text; } }
    public SetupButton UpdateButtonControl { get { return updateBtn; } }
    public string StateText { get { return state.Text; } }
    public string SupportPillText { get { return supportPill.Text; } }
    public bool MutationsEnabled { get { return path.Enabled && browse.Enabled && search.Enabled && actionButtons.All(b => b.Enabled); } }
    public SetupGroup LocationGroupControl { get { return location; } }
    public SetupGroup MessagesGroupControl { get { return messages; } }
    public SetupPathBox PathBoxControl { get { return path; } }
    public SetupStatusPill SupportPillControl { get { return supportPill; } }
    public SetupToggleSwitch ThemeToggleControl { get { return themeToggle; } }
    public SetupTextDialog CreateAboutDialogForTest() { return SetupTextDialog.CreateAbout(Palette, FormatAboutTitle, FormatAboutContent); }
    public Func<string, bool> TestLaunchConfirm;
    public Func<string, bool> TestUnsupportedTrialConfirm;
    public Action<string> TestLaunchAction;
    public bool TestClosed { get; private set; }
#endif
}

// Rounded non-Win32 modal sheet + elevated message card + bottom full-pill buttons (+ optional bottom-left language switch for About)
public sealed class SetupTextDialog : SetupWindow {
    readonly bool isConfirmation;
    readonly Func<string> dynamicTitleProvider;
    readonly Func<string> dynamicContentProvider;
    readonly SetupGroup card;
    readonly TextBox text;
    readonly SetupButton ok;
    readonly SetupButton cancel;
    readonly SetupButton langSwitch;
    readonly SetupButton extraLeftBtn;
    Font boldFont;
    Font smallFont;
    int cachedFontsDpi = -1;

    public static SetupTextDialog CreateAbout(SetupPalette palette, Func<string> titleProvider, Func<string> contentProvider) {
        return new SetupTextDialog(palette, titleProvider, contentProvider, true);
    }

    public static SetupTextDialog CreateUpdatePrompt(
        SetupPalette palette,
        string title,
        string content,
        bool confirmation,
        string okText,
        string cancelText,
        string extraLeftText,
        Action extraLeftAction) {
        return new SetupTextDialog(palette, () => title, () => content, confirmation, okText, cancelText, confirmation, false, extraLeftText, extraLeftAction);
    }

    public SetupTextDialog(SetupPalette palette, string title, string content, bool confirmation,
        string okText = null, string cancelText = null, bool defaultAccept = false)
        : this(palette, () => title, () => content, confirmation, okText, cancelText, defaultAccept, false, null, null) { }

    SetupTextDialog(SetupPalette palette, Func<string> titleProvider, Func<string> contentProvider, bool showLanguageSwitch)
        : this(palette, titleProvider, contentProvider, false, null, null, false, showLanguageSwitch, null, null) { }

    SetupTextDialog(SetupPalette palette, Func<string> titleProvider, Func<string> contentProvider, bool confirmation,
        string okText, string cancelText, bool defaultAccept, bool showLanguageSwitch,
        string extraLeftText, Action extraLeftAction)
        : base(palette, titleProvider != null ? titleProvider() : "", false, false) {
        isConfirmation = confirmation;
        dynamicTitleProvider = showLanguageSwitch ? titleProvider : null;
        dynamicContentProvider = showLanguageSwitch ? contentProvider : null;
        ShowInTaskbar = false;
        StartPosition = FormStartPosition.CenterParent;

        card = new SetupGroup(palette, "");
        text = new TextBox {
            Text = contentProvider != null ? contentProvider() : "",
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
            Text = String.IsNullOrEmpty(okText) ? SetupLang.OkLabel : okText,
            Variant = SetupButtonVariant.PrimaryPill,
            DialogResult = DialogResult.OK
        };
        Controls.Add(card);
        Controls.Add(ok);
        AcceptButton = ok;

        if (confirmation) {
            cancel = new SetupButton(palette) {
                Text = String.IsNullOrEmpty(cancelText) ? SetupLang.CancelLabel : cancelText,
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

        if (showLanguageSwitch) {
            langSwitch = new SetupButton(palette) {
                Text = SetupLang.AboutLangSwitchLabel,
                Variant = SetupButtonVariant.ChipPill,
                VectorIcon = SetupIcon.Globe,
                AccessibleName = SetupLang.AboutLangSwitchAccessible
            };
            langSwitch.Click += (s, e) => SetupLang.Toggle();
            Controls.Add(langSwitch);
            SetupLang.LanguageChanged += OnDialogLanguageChanged;
        } else if (!String.IsNullOrEmpty(extraLeftText) && extraLeftAction != null) {
            extraLeftBtn = new SetupButton(palette) {
                Text = extraLeftText,
                Variant = SetupButtonVariant.ChipPill,
                VectorIcon = SetupIcon.External
            };
            extraLeftBtn.Click += (s, e) => extraLeftAction();
            Controls.Add(extraLeftBtn);
        }

        ApplyDpiLayout();
        UpdateChromeBounds();
    }

    void RefreshLocalizedDialog() {
        if (IsDisposed) return;
        if (dynamicTitleProvider != null) SetCaptionTitle(dynamicTitleProvider());
        if (dynamicContentProvider != null) {
            text.Text = dynamicContentProvider();
            text.Select(0, 0);
        }
        ok.Text = SetupLang.OkLabel;
        if (langSwitch != null) {
            langSwitch.Text = SetupLang.AboutLangSwitchLabel;
            langSwitch.AccessibleName = SetupLang.AboutLangSwitchAccessible;
        }
        RefreshChromeLanguage();
        ApplyDpiLayout();
        UpdateChromeBounds();
        Invalidate(true);
    }

    void OnDialogLanguageChanged(object sender, EventArgs e) {
        if (IsDisposed) return;
        if (IsHandleCreated && InvokeRequired) {
            try { BeginInvoke((Action)RefreshLocalizedDialog); } catch { }
        } else {
            RefreshLocalizedDialog();
        }
    }

    protected override void ApplyDpiLayout() {
        if (card == null || text == null || ok == null) return;
        SuspendLayout();
        card.SuspendLayout();
        try {
            Font oldBold = null, oldSmall = null;
            if (cachedFontsDpi != CurrentDpi || boldFont == null || smallFont == null) {
                oldBold = boldFont;
                oldSmall = smallFont;
                boldFont = MakeFont(9.5f, FontStyle.Bold);
                smallFont = MakeFont(8.5f, FontStyle.Regular);
                cachedFontsDpi = CurrentDpi;
            }

            text.Font = Font;
            card.UpdateDpi(CurrentDpi, Font);
            ok.UpdateDpi(CurrentDpi, boldFont);
            if (cancel != null) cancel.UpdateDpi(CurrentDpi, Font);
            SetupButton leftChip = langSwitch ?? extraLeftBtn;
            if (leftChip != null) leftChip.UpdateDpi(CurrentDpi, smallFont);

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
            var leftSz = leftChip != null ? leftChip.MeasureIdealSize(CurrentDpi, 112, compactH ? 26 : 30) : Size.Empty;
            int btnW = Math.Max(okSz.Width, cancelSz.Width);
            int btnH = Math.Max(okSz.Height, Math.Max(cancelSz.Height, leftSz.Height));

            int rightButtonsW = cancel != null ? (btnW * 2 + btnGap) : btnW;
            int minButtonsW = leftChip != null ? (leftSz.Width + btnGap + rightButtonsW) : rightButtonsW;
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
            int rightEdgeLeftMost = okX;
            if (cancel != null) {
                int cancelX = okX - btnGap - btnW;
                cancel.SetBounds(cancelX, btnY, btnW, btnH);
                rightEdgeLeftMost = cancelX;
            }
            if (leftChip != null) {
                int leftY = btnY + (btnH - leftSz.Height) / 2;
                int maxLeftW = Math.Max(S(80), rightEdgeLeftMost - btnGap - padOuter);
                leftChip.SetBounds(padOuter, leftY, Math.Min(leftSz.Width, maxLeftW), leftSz.Height);
            }

            ClientSize = new Size(totalW, btnY + btnH + padOuter);
            if (oldBold != null && !ReferenceEquals(oldBold, boldFont) && !ReferenceEquals(oldBold, ok.Font)) oldBold.Dispose();
            if (oldSmall != null && !ReferenceEquals(oldSmall, smallFont) && (leftChip == null || !ReferenceEquals(oldSmall, leftChip.Font))) oldSmall.Dispose();
        } finally {
            card.ResumeLayout(true);
            ResumeLayout(true);
        }
    }

    protected override void Dispose(bool disposing) {
        if (disposing && langSwitch != null) {
            SetupLang.LanguageChanged -= OnDialogLanguageChanged;
        }
        base.Dispose(disposing);
        if (disposing) {
            if (boldFont != null) { boldFont.Dispose(); boldFont = null; }
            if (smallFont != null) { smallFont.Dispose(); smallFont = null; }
        }
    }

#if TEST
    public SetupButton LangSwitchButton { get { return langSwitch; } }
    public SetupButton OkButtonControl { get { return ok; } }
    public string DialogBodyText { get { return text.Text; } }
    public string CaptionText { get { return Text; } }
#endif
}
