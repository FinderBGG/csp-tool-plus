using System;
using System.IO;
using System.Linq;
using System.Collections.Generic;
using System.Diagnostics;
using System.Reflection;
using System.Threading;

public class StartupStatus {
    public string build, exe, utc, phase, reason;
    public int pid;
}

public class TrialObservation {
    public bool TargetRunning, DirectoryBusy, TargetExited;
    DateTime? nowUtc;
    public DateTime NowUtc { get { return nowUtc ?? DateTime.UtcNow; } set { nowUtc = value; } }
    public StartupStatus Status;
}

public static class TrialMonitor {
    public const string Build = "CSPPlus-ui-trial-20261008";
    const string StartupTimeout = "No successful startup receipt within 15 minutes.";

    static bool StartupTime(StartupStatus status, DateTime now, out DateTime written) {
        written = DateTime.MinValue;
        if (status == null || !DateTime.TryParse(status.utc, null, System.Globalization.DateTimeStyles.RoundtripKind, out written)) return false;
        written = written.ToUniversalTime();
        return written <= now;
    }

    public static string QuoteArgument(string value) {
        var result = new System.Text.StringBuilder("\"");
        int slashes = 0;
        foreach (char ch in value) {
            if (ch == '\\') { slashes++; continue; }
            result.Append('\\', ch == '"' ? slashes * 2 + 1 : slashes);
            result.Append(ch);
            slashes = 0;
        }
        result.Append('\\', slashes * 2);
        return result.Append('"').ToString();
    }

    public static void Start(string root, string installReport, string installationId) {
        if (String.IsNullOrEmpty(installationId)) throw new ArgumentException("Installation identity missing.");
        var worker = new ProcessStartInfo(Assembly.GetExecutingAssembly().Location,
            "--monitor " + QuoteArgument(root) + " " + QuoteArgument(installReport) + " " + QuoteArgument(installationId)) {
            UseShellExecute = false, CreateNoWindow = true, WindowStyle = ProcessWindowStyle.Hidden
        };
        using (var p = Process.Start(worker)) {
            if (p == null) throw new Exception("Monitor process missing.");
        }
    }

    static void WriteReceipt(string root, InstallReceipt receipt, string expectedHash, string expectedId) {
        string path = Engine.Safe(root, Engine.ReceiptName), temp = path + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try {
            byte[] bytes = new System.Text.UTF8Encoding(false).GetBytes(Engine.Json.Serialize(receipt));
            using (var stream = new FileStream(temp, FileMode.CreateNew, FileAccess.Write, FileShare.None, 4096, FileOptions.WriteThrough)) {
                stream.Write(bytes, 0, bytes.Length);
                stream.Flush(true);
            }
            if (Engine.ExistingHash(path) != expectedHash || Engine.InstallationIdentity(Engine.ReadReceipt(root)) != expectedId)
                throw new IOException("安装代次或记录已改变，旧监测停止写入。");
            File.Replace(temp, path, null);
        } finally {
            if (File.Exists(temp)) File.Delete(temp);
        }
    }

    public static string Step(string root, Report report, TrialObservation observation, Action closed, string expectedInstallationId) {
        if (String.IsNullOrEmpty(expectedInstallationId)) throw new ArgumentException("Installation identity missing.");
        using (Engine.LockTarget(root)) {
            if (!File.Exists(Engine.Safe(root, Engine.ReceiptName))) return "superseded";
            string receiptHash;
            var r = Engine.ReadReceipt(root, out receiptHash);
            if (Engine.InstallationIdentity(r) != expectedInstallationId) {
                report.Event("monitor_installation_changed", new { expected = expectedInstallationId, actual = Engine.InstallationIdentity(r) });
                return "superseded";
            }
            if (File.Exists(Engine.Safe(root, Engine.PendingName))) return "waiting_for_recovery";
            if (!r.TrialPending) return "verified";
            DateTime installed = DateTime.Parse(r.InstalledUtc, null, System.Globalization.DateTimeStyles.RoundtripKind).ToUniversalTime();
            var s = observation.Status;
            DateTime written = DateTime.MinValue, now = observation.NowUtc.ToUniversalTime();
            bool fresh = s != null && !String.IsNullOrEmpty(s.exe) && s.build == Build &&
                String.Equals(Path.GetFullPath(s.exe), Engine.ReceiptExecutable(root, r), StringComparison.OrdinalIgnoreCase) &&
                StartupTime(s, now, out written) && written >= installed;
            if (fresh) report.Fields["startupReceipt"] = s;
            if (fresh && s.phase == "failed") r.TrialFailure = "Plugin startup failed: " + s.reason;
            bool softTimeout = String.Equals(r.TrialFailure, StartupTimeout, StringComparison.Ordinal);
            if ((String.IsNullOrEmpty(r.TrialFailure) || softTimeout) && fresh && s.phase == "ready" && observation.TargetRunning) {
                if (now - written < TimeSpan.FromSeconds(10)) return "waiting";
                if (softTimeout) report.Event("startup_timeout_recovered", r.TrialFailure);
                r.TrialFailure = null;
                r.TrialPending = false;
                WriteReceipt(root, r, receiptHash, expectedInstallationId);
                report.Event("startup_verified", s);
                return "verified";
            }
            if (String.IsNullOrEmpty(r.TrialFailure) && observation.TargetExited)
                r.TrialFailure = "Selected program exited before startup verification completed.";
            if (observation.TargetRunning && (String.IsNullOrEmpty(r.TrialFailure) || softTimeout) && (softTimeout || now - installed > TimeSpan.FromMinutes(15)))
                return "waiting_for_startup";
            if (String.IsNullOrEmpty(r.TrialFailure) && !observation.TargetRunning && now - installed > TimeSpan.FromMinutes(15))
                r.TrialFailure = StartupTimeout;
            if (String.IsNullOrEmpty(r.TrialFailure)) return "waiting";
            report.Fields["trialFailure"] = r.TrialFailure;
            report.Fields["trialReceipt"] = r;
            WriteReceipt(root, r, receiptHash, expectedInstallationId);
            if (observation.DirectoryBusy) return "waiting_for_exit";
            if (r.OriginalExecutableHash != null && Engine.HashFile(Engine.Safe(Engine.Safe(root, r.Backup), Engine.ExecutableName(r))) != r.OriginalExecutableHash)
                throw new Exception("主程序备份校验失败，保留现场供人工恢复。");
            report.Event("trial_failed", r.TrialFailure);
            Diagnostics.RuntimeLogs(Engine.ReceiptExecutable(root, r), report);
            Engine.UninstallFiles(root, report, closed, false, expectedInstallationId);
            return "rolled_back";
        }
    }

    public static int Run(string root, string installReport, string expectedInstallationId) {
        Report report = null;
        try {
            Engine.LoadPayload();
            if (String.IsNullOrEmpty(expectedInstallationId)) throw new ArgumentException("Installation identity missing.");
            string exe = Engine.ReceiptExecutable(root, Engine.ReadReceipt(root));
            report = new Report("trial-monitor", exe, Path.GetDirectoryName(installReport));
            report.Fields["installationReport"] = installReport;
            report.Fields["installationId"] = expectedInstallationId;
            bool seen = false;
            string last = "";
            DateTime deadline = DateTime.UtcNow.AddHours(2);
            while (DateTime.UtcNow < deadline) {
                if (!File.Exists(Engine.Safe(root, Engine.ReceiptName))) {
                    report.Finish(false, "安装记录已移除；停止验证。");
                    return 1;
                }
                var o = new TrialObservation();
                var pids = new HashSet<int>();
                foreach (var process in TargetProcesses.Observe(exe)) {
                    o.DirectoryBusy |= process.BlocksTarget;
                    if (process.IsTarget) { o.TargetRunning = true; pids.Add(process.Pid); }
                }
                o.TargetExited = seen && !o.TargetRunning;
                seen |= o.TargetRunning;
                string runtime = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "CSPPlus", "runtime");
                if (Directory.Exists(runtime))
                    foreach (string file in Directory.GetFiles(runtime, "runtime-*.json")) try {
                        if (new FileInfo(file).Length > 16384) continue;
                        var status = Engine.Json.Deserialize<StartupStatus>(File.ReadAllText(file));
                        DateTime statusUtc, currentUtc;
                        if (status != null && status.build == Build && !String.IsNullOrEmpty(status.exe) &&
                            StartupTime(status, o.NowUtc, out statusUtc) &&
                            String.Equals(Path.GetFullPath(status.exe), exe, StringComparison.OrdinalIgnoreCase) &&
                            (pids.Contains(status.pid) || !o.TargetRunning) &&
                            (o.Status == null || !StartupTime(o.Status, o.NowUtc, out currentUtc) || statusUtc > currentUtc))
                            o.Status = status;
                    } catch { }
                string state;
                try { state = Step(root, report, o, () => Engine.Closed(exe), expectedInstallationId); }
                catch (TimeoutException) { Thread.Sleep(2000); continue; }
                report.Fields["trialState"] = state;
                if (state != last) {
                    report.Event("trial_state", state);
                    last = state;
                    if (state == "waiting_for_exit") report.Finish(false, "试装失败，等待目标程序退出后自动回滚。不会强制结束进程。");
                    if (state == "waiting_for_recovery") report.Finish(false, "发现未完成安装事务，暂不更新验证状态。请退出程序后重新运行安装或卸载恢复。");
                }
                if (state == "verified") { report.Finish(true, "本次初始化通过；实际画面与全部功能仍需验证。"); return 0; }
                if (state == "superseded") { report.Finish(true, "安装已移除或代次改变，旧监测已停止，不更改当前安装。"); return 0; }
                if (state == "rolled_back") { report.Finish(false, "试装失败，已恢复安装前组件。主程序备份保留。"); return 1; }
                Thread.Sleep(2000);
            }
            report.Finish(false, "验证或恢复尚未完成，安装/待恢复记录已保留。请退出程序后重新运行安装器恢复。");
            return 1;
        } catch (Exception e) {
            if (report != null) { report.Event("monitor_error", e.ToString()); try { report.Finish(false, e.Message); } catch { } }
            return 2;
        }
    }
}
