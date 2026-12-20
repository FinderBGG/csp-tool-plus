using System;
using System.IO;
using System.Collections.Generic;
using System.Drawing;
using System.Diagnostics;
using System.Text;
using System.Windows.Forms;
using System.Threading.Tasks;

public sealed class RunnerResult {
    public int ExitCode;
    public string Message;
    public string NormalizedTarget;
    public string HostSha256;
    public string PackageVersion = PackageIdentity.Version;
    public HostSupportState SupportState = HostSupportState.Unknown;
    public DeploymentOutcome Outcome = DeploymentOutcome.None;
    public VerificationState Verification = VerificationState.NotApplicable;
    public WriteAccessState WriteAccess = WriteAccessState.NotChecked;
    public string WriteAccessError;
    public string ComponentState;
    public int ProfileRevision;
    public bool DependenciesOk;
    public string ReportPath;
    public string TrialNotice;
    public bool? MonitorAlive;
    public bool PendingActionRequired;
    public string InstallationId;

    public Dictionary<string, object> ToMachineObject() {
        return new Dictionary<string, object> {
            { "exitCode", ExitCode },
            { "packageVersion", PackageVersion },
            { "supported", SupportState == HostSupportState.Supported },
            { "supportState", SupportState.ToString() },
            { "outcome", Outcome.ToString() },
            { "verification", Verification.ToString() },
            { "monitorAlive", MonitorAlive },
            { "pendingActionRequired", PendingActionRequired },
            { "installationId", InstallationId },
            { "trialNotice", TrialNotice },
            { "writeAccess", WriteAccess.ToString() },
            { "writeAccessError", WriteAccessError },
            { "componentState", ComponentState },
            { "profileRevision", ProfileRevision },
            { "dependenciesOk", DependenciesOk },
            { "hostSha256", HostSha256 },
            { "normalizedTarget", NormalizedTarget },
            { "reportPath", ReportPath },
            { "message", Message }
        };
    }
}

public static class Runner {
    public static string LastReport;
    public static string LastReportWarning;

    static void RememberReport(Report report) {
        if (report != null && !String.IsNullOrEmpty(report.DirectoryPath) && Directory.Exists(report.DirectoryPath))
            LastReport = report.DirectoryPath;
    }

    internal static bool CompleteReport(Report report, bool success, ref string message) {
        if (report == null) return false;
        try {
            report.Finish(success, message);
            RememberReport(report);
            if (!String.IsNullOrEmpty(report.ArchivePath) && File.Exists(report.ArchivePath))
                message += SetupLang.T("\r\n报告：", "\r\nReport: ") + report.ArchivePath;
            else if (!String.IsNullOrEmpty(report.DirectoryPath) && Directory.Exists(report.DirectoryPath))
                message += SetupLang.T("\r\n记录：", "\r\nLog: ") + report.DirectoryPath;
            return true;
        } catch (Exception e) {
            LastReportWarning = SetupLang.T("报告保存或导出失败：", "Failed to save or export report: ") + e.Message;
            message += "\r\n" + LastReportWarning;
            RememberReport(report);
            if (!String.IsNullOrEmpty(report.DirectoryPath) && Directory.Exists(report.DirectoryPath))
                message += SetupLang.T("\r\n已有记录：", "\r\nExisting log: ") + report.DirectoryPath;
            report.Event("report_finalization_failed", e.Message);
            return false;
        }
    }

    public static DiscoveryResult FindTargets(string output) {
        LastReportWarning = null;
        var report = new Report("discover", "", output);
        RememberReport(report);
        DiscoveryResult result;
        try {
            result = Discovery.Find();
            report.Fields["discovery"] = result;
        } catch (Exception e) {
            report.Fields["exception"] = e.ToString();
            string failure = e.Message;
            CompleteReport(report, false, ref failure);
            throw;
        }
        string message = SetupLang.F(
            "找到 {0} 个主程序路径；自动查找不代表兼容性验证。",
            "Found {0} host executable path(s); auto-detection does not verify compatibility.",
            result.Targets.Count);
        CompleteReport(report, true, ref message);
        return result;
    }

    public static int Run(string action, string exe, string output, out string message) {
        var detailed = RunDetailed(action, exe, output, false, true);
        message = detailed.Message;
        return detailed.ExitCode;
    }

    public static RunnerResult RunDetailed(string action, string exe, string output, bool allowUnsupportedTrial = false, bool redactPrivacy = true, string expectedInstallationId = null) {
        LastReportWarning = null;
        Report report = null;
        Engine.HostReadSession hostSession = null;
        var res = new RunnerResult();
        string message = "";
        int code = 0;
        try {
            report = new Report(action, exe, output, redactPrivacy);
            RememberReport(report);
            Engine.LoadPayload();
            exe = Engine.NormalizeExecutable(exe);
            res.NormalizedTarget = exe;
            report.SetTarget(exe);

            // P02: Open and hash host EXE ONCE under a read-only lock, then reuse across Inspect + Install/Check.
            if ((action == "install" || action == "check") && File.Exists(exe)) {
                hostSession = Engine.HostReadSession.OpenAndHash(exe);
            }
            string precomputedHash = hostSession != null ? hostSession.Sha256 : null;

            bool inspectOptional = action == "uninstall" || action == "resume-monitor" || action == "confirm-keep" || action == "restore-trial";
            if (inspectOptional) {
                try { Diagnostics.Inspect(exe, report, precomputedHash); } catch (Exception e) { report.Event("host_diagnostics_unavailable", e.Message); }
            } else {
                Diagnostics.Inspect(exe, report, precomputedHash);
            }
            res.HostSha256 = report.Fields.ContainsKey("exeSha256") ? report.Fields["exeSha256"] as string : precomputedHash;
            res.ComponentState = report.Fields.ContainsKey("componentState") ? report.Fields["componentState"] as string : null;
            if (report.Fields.ContainsKey("selectedProfileRevision") && report.Fields["selectedProfileRevision"] is int)
                res.ProfileRevision = (int)report.Fields["selectedProfileRevision"];
            if (report.Fields.ContainsKey("exactHostMatch") && report.Fields["exactHostMatch"] is bool)
                res.SupportState = (bool)report.Fields["exactHostMatch"] ? HostSupportState.Supported : HostSupportState.Unsupported;
            if (report.Fields.ContainsKey("targetWriteAccessState") && report.Fields["targetWriteAccessState"] is string) {
                WriteAccessState parsedAccess;
                if (Enum.TryParse((string)report.Fields["targetWriteAccessState"], out parsedAccess))
                    res.WriteAccess = parsedAccess;
            }
            if (report.Fields.ContainsKey("targetWriteAccessError"))
                res.WriteAccessError = report.Fields["targetWriteAccessError"] as string;

            if (action == "install") {
                message = Engine.Install(exe, report, allowUnsupportedTrial, hostSession);
                res.DependenciesOk = true;
                res.Outcome = res.SupportState == HostSupportState.Supported ? DeploymentOutcome.Installed : DeploymentOutcome.TrialInstalled;
                res.Verification = VerificationState.Pending;
            } else if (action == "uninstall") {
                message = Engine.Uninstall(exe, report);
                res.Outcome = DeploymentOutcome.Uninstalled;
            } else if (action == "resume-monitor") {
                message = Engine.ResumeTrialMonitor(exe, report, expectedInstallationId);
                res.Outcome = DeploymentOutcome.Recovered;
                res.Verification = VerificationState.Pending;
            } else if (action == "confirm-keep") {
                message = Engine.ConfirmKeepInstall(exe, report, expectedInstallationId);
                res.Outcome = DeploymentOutcome.Recovered;
                res.Verification = VerificationState.Verified;
            } else if (action == "restore-trial") {
                message = Engine.RestoreTrialInstall(exe, report, expectedInstallationId);
                res.Outcome = DeploymentOutcome.Recovered;
            } else if (action == "report") {
                Diagnostics.RuntimeLogs(exe, report);
                DiagnosticEvidence.Collect(exe, report);
                message = DiagnosticEvidence.Summary(report);
            } else if (action == "check") {
                Engine.Supported(exe);
                string root = Engine.Root(exe);
                Engine.Dependencies(root);
                res.DependenciesOk = true;
                string hash = res.HostSha256 ?? Engine.HashFile(exe);
                res.HostSha256 = hash;
                bool known = Engine.KnownHost(hash);
                res.SupportState = known ? HostSupportState.Supported : HostSupportState.Unsupported;
                message = known ? SetupLang.CheckSupportedLine : SetupLang.CheckUnsupportedLine;

                string compState = res.ComponentState;
                if (compState == "matches_release")
                    message += SetupLang.T("\r\n当前目录组件状态：已部署且完全匹配此发行版。", "\r\nInstalled components: Deployed and fully matching this release.");
                else if (compState == "incomplete_or_different")
                    message += SetupLang.T("\r\n当前目录组件状态：检测到旧版或部分组件文件。", "\r\nInstalled components: Older or partial component files detected.");

                // I09 + I05: Only attribute verification state when the receipt matches THIS exact executable & host hash,
                // and actively check receipt age + monitor process liveness so lost/expired monitors surface recovery options.
                if (File.Exists(Engine.Safe(root, Engine.PendingName))) {
                    res.PendingActionRequired = true;
                    res.TrialNotice = SetupLang.T(
                        "检测到未完成的安装事务（CSPPlus-pending.json）。请退出主程序后重新点击“安装插件”或“卸载”自动完成事务恢复。",
                        "An unfinished installation transaction (CSPPlus-pending.json) was found. Close the host application and run Install or Uninstall to recover.");
                    message += "\r\n" + res.TrialNotice;
                } else if (File.Exists(Engine.Safe(root, Engine.ReceiptName))) {
                    try {
                        var rec = Engine.ReadReceipt(root);
                        Engine.MatchReceiptTarget(exe, rec);
                        string recId = Engine.InstallationIdentity(rec);
                        res.InstallationId = recId;
                        bool hostHashMatchesReceipt = rec.OriginalExecutableHash == null ||
                            String.Equals(rec.OriginalExecutableHash, hash, StringComparison.OrdinalIgnoreCase);
                        if (!hostHashMatchesReceipt) {
                            res.Verification = VerificationState.NotApplicable;
                            res.TrialNotice = SetupLang.T(
                                "提示：当前主程序内容与上次安装记录不一致（主程序可能已更新）；请重新检查并按需重新安装。",
                                "Notice: The host executable changed since the last installation receipt; re-check and reinstall if needed.");
                            message += "\r\n" + res.TrialNotice;
                        } else if (rec.TrialPending) {
                            DateTime windowStart = TrialMonitor.GetMonitorWindowStartUtc(rec);
                            TimeSpan age = DateTime.UtcNow - windowStart;
                            bool monitorAlive = TrialMonitor.IsMonitorAlive(recId);
                            res.MonitorAlive = monitorAlive;
                            bool expired = String.Equals(rec.TrialState, "expired_unverified", StringComparison.Ordinal) ||
                                           age >= TrialMonitor.MonitorWindowDuration;
                            if (expired) {
                                res.Verification = VerificationState.ExpiredUnverified;
                                res.PendingActionRequired = true;
                                res.TrialNotice = SetupLang.T(
                                    "启动验证状态：上次 2 小时验证监测已到期且未完成（expired_unverified）。您可选择“恢复监测（--resume-monitor）”、“确认保留（--confirm-keep）”或“还原/卸载（--restore-trial）”。",
                                    "Startup verification: Previous 2-hour monitor window expired unverified (expired_unverified). Choose Resume Monitor (--resume-monitor), Keep (--confirm-keep), or Restore/Uninstall (--restore-trial).");
                            } else if (!monitorAlive) {
                                res.Verification = VerificationState.Pending;
                                res.PendingActionRequired = true;
                                res.TrialNotice = SetupLang.T(
                                    "启动验证状态：安装仍待验证，但后台监测进程已不存在（可能因重启/断电中断）。您可选择“恢复监测（--resume-monitor）”、“确认保留（--confirm-keep）”或“还原/卸载（--restore-trial）”。",
                                    "Startup verification: Installation is still pending, but the background monitor process is no longer running (e.g. after reboot/power loss). Choose Resume Monitor (--resume-monitor), Keep (--confirm-keep), or Restore/Uninstall (--restore-trial).");
                            } else if (rec.TrialState == "exited_early_retry") {
                                res.Verification = VerificationState.Pending;
                                res.TrialNotice = SetupLang.T(
                                    "启动验证状态：上次已收到就绪回执但提前退出；后台监测仍在运行，下次启动保持运行 10 秒即可完成验证。",
                                    "Startup verification: A ready receipt was seen before an early exit; background monitor is active — keep the host open for 10 seconds on next launch to finalize verification.");
                            } else {
                                res.Verification = VerificationState.Pending;
                                res.TrialNotice = SetupLang.T(
                                    "启动验证状态：后台监测运行中，请启动主程序并保持运行 10 秒完成验证。",
                                    "Startup verification: Background monitor is running; launch the host and keep it open for 10 seconds to complete verification.");
                            }
                            message += "\r\n" + res.TrialNotice;
                        } else {
                            res.Verification = rec.StartupDegraded ? VerificationState.Degraded : VerificationState.Verified;
                        }
                    } catch (Exception recEx) {
                        res.Verification = VerificationState.NotApplicable;
                        report.Event("receipt_check_not_applicable", recEx.Message);
                    }
                }

                string writeErr;
                res.WriteAccess = Engine.CheckDirectoryWriteAccess(root, out writeErr);
                res.WriteAccessError = writeErr;
                if (res.WriteAccess == WriteAccessState.AccessDenied && !Engine.IsAdministrator())
                    message += SetupLang.T("\r\n权限提示：目标目录受系统保护，安装或卸载时将请求管理员权限。", "\r\nPermission notice: Target directory is protected; administrator privileges will be requested when installing or uninstalling.");
                else if (res.WriteAccess == WriteAccessState.UnknownError)
                    message += SetupLang.T("\r\n目录可写性异常：", "\r\nDirectory write-check error: ") + writeErr;
            } else {
                throw new Exception("Unknown action. Use --discover, --check, --install, --uninstall, --report, --resume-monitor, --confirm-keep, or --restore-trial.");
            }
        } catch (UnsupportedHostException uhe) {
            code = 1;
            message = uhe.Message;
            res.SupportState = HostSupportState.Unsupported;
            res.Outcome = DeploymentOutcome.BlockedUnsupported;
            if (report != null) report.Fields["unsupportedBlocked"] = true;
        } catch (Exception e) {
            code = 1;
            message = e.Message;
            if (res.SupportState == HostSupportState.Unknown && action == "check")
                res.SupportState = HostSupportState.InvalidHost;
            for (Exception reason = e; reason != null; reason = reason.InnerException)
                if (reason is UnauthorizedAccessException) {
                    res.WriteAccess = WriteAccessState.AccessDenied;
                    message += SetupLang.T(
                        "\r\n目标目录需要更高权限；请右键以“以管理员身份运行”此安装器后重试。",
                        "\r\nAdministrator privileges are required for this directory. Right-click the installer and choose \"Run as administrator\", then try again.");
                    break;
                }
            if (report != null) {
                report.Fields["exception"] = e.ToString();
                try {
                    if (action == "report") {
                        Diagnostics.RuntimeLogs(exe, report);
                        DiagnosticEvidence.Collect(exe, report);
                    }
                } catch (Exception logError) {
                    report.Event("runtime_collection_failed", logError.Message);
                }
            }
        } finally {
            if (hostSession != null) hostSession.Dispose();
        }
        bool reported = CompleteReport(report, code == 0, ref message);
        if (!reported && code == 0 && action == "report") code = 2;
        res.ExitCode = code;
        res.Message = message;
        res.ReportPath = report != null ? (report.ArchivePath ?? report.DirectoryPath) : null;
        return res;
    }
}

public static class Program {
    // I09: Write strict UTF-8 bytes directly to the OS stdout handle so /target:winexe redirected pipes
    // never fall back to local ANSI/GBK codepages or corrupt supplementary Unicode characters (emoji).
    static void WriteUtf8StdOutLine(string text) {
        byte[] bytes = new UTF8Encoding(false).GetBytes((text ?? "") + "\n");
        using (Stream stdout = Console.OpenStandardOutput()) {
            stdout.Write(bytes, 0, bytes.Length);
            stdout.Flush();
        }
    }

    [STAThread]
    public static int Main(string[] args) {
        DpiSupport.EnablePerMonitorV2();
        bool allowUnsupportedTrial = false;
        bool jsonOutput = false;
        bool fullUnredacted = false;
        string expectedInstallationId = null;
        var filtered = new List<string>();
        for (int i = 0; i < args.Length; i++) {
            if (args[i] == "--lang" && i + 1 < args.Length) {
                AppLanguage parsed;
                if (SetupLang.TryParseCode(args[++i], out parsed)) SetupLang.Current = parsed;
                continue;
            }
            if (args[i] == "--installation-id" && i + 1 < args.Length) {
                expectedInstallationId = args[++i];
                continue;
            }
            if (args[i] == "--allow-unsupported-trial") { allowUnsupportedTrial = true; continue; }
            if (args[i] == "--json") { jsonOutput = true; continue; }
            if (args[i] == "--full-unredacted") { fullUnredacted = true; continue; }
            filtered.Add(args[i]);
        }
        args = filtered.ToArray();
        if (args.Length == 4 && args[0] == "--monitor") return TrialMonitor.Run(args[1], args[2], args[3]);
        if (args.Length > 0 && args[0] == "--monitor") return 2;
        if (args.Length >= 2 && args[0] == "--gui-target") {
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            Application.Run(new SetupForm(args[1]));
            return 0;
        }
        if (args.Length > 0) {
            string output = null;
            for (int i = 1; i + 1 < args.Length; i++)
                if (args[i] == "--output") output = args[++i];
            if (args[0] == "--discover") try {
                WriteUtf8StdOutLine(Engine.Json.Serialize(Runner.FindTargets(output)));
                return 0;
            } catch (Exception e) {
                WriteUtf8StdOutLine(e.Message);
                return 1;
            }
            if (args[0] == "--check-update") {
                string hostSha = null;
                if (args.Length > 1 && !String.IsNullOrWhiteSpace(args[1]) && !args[1].StartsWith("--", StringComparison.Ordinal)) {
                    try {
                        string normExe = Engine.NormalizeExecutable(args[1]);
                        if (File.Exists(normExe)) hostSha = Engine.HashFile(normExe);
                    } catch { }
                }
                var upd = UpdateChecker.CheckForUpdates(PackageIdentity.Version, hostSha);
                if (jsonOutput) {
                    WriteUtf8StdOutLine(Engine.Json.Serialize(upd.ToMachineObject()));
                } else {
                    WriteUtf8StdOutLine(UpdateChecker.FormatCheckSummary(upd));
                }
                return upd.Status == UpdateCheckStatus.Failed ? 1 : 0;
            }
            var res = Runner.RunDetailed(args[0].TrimStart('-'), args.Length > 1 ? args[1] : "", output, allowUnsupportedTrial, !fullUnredacted, expectedInstallationId);
            if (jsonOutput) {
                WriteUtf8StdOutLine(Engine.Json.Serialize(res.ToMachineObject()));
            } else {
                WriteUtf8StdOutLine(res.Message);
            }
            return res.ExitCode;
        }
        Application.EnableVisualStyles();
        Application.SetCompatibleTextRenderingDefault(false);
        Application.Run(new SetupForm());
        return 0;
    }
}
