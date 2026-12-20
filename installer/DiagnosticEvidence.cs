using System;
using System.IO;
using System.Linq;
using System.Collections;
using System.Collections.Generic;
using System.Text;
using System.Globalization;

public static class DiagnosticEvidence {
    const int JsonLimit = 512 * 1024;
    class Operation {
        public string Directory, Action, State, Utc;
        public DateTime Time;
        public Dictionary<string, object> Data;
        public byte[] Bytes;
    }

    static object Get(Dictionary<string, object> data, string key) { object value; return data.TryGetValue(key, out value) ? value : null; }
    static string Text(Dictionary<string, object> data, string key) { return Get(data, key) as string; }
    static DateTime Time(string value) { DateTime result; return DateTime.TryParse(value, CultureInfo.InvariantCulture, DateTimeStyles.RoundtripKind, out result) ? result.ToUniversalTime() : DateTime.MinValue; }
    static bool Same(string first, string second) { try { return !String.IsNullOrWhiteSpace(first) && !String.IsNullOrWhiteSpace(second) && String.Equals(Path.GetFullPath(first), Path.GetFullPath(second), StringComparison.OrdinalIgnoreCase); } catch { return false; } }

    static byte[] Read(string path, int limit) {
        using (var input = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete)) {
            if (input.Length > limit) throw new IOException("Diagnostic file exceeds size limit.");
            using (var reader = new BinaryReader(input)) {
                byte[] bytes = reader.ReadBytes(limit + 1);
                if (bytes.Length > limit) throw new IOException("Diagnostic file grew beyond size limit.");
                return bytes;
            }
        }
    }

    static Dictionary<string, object> Parse(byte[] bytes) {
        string text = new UTF8Encoding(false, true).GetString(bytes).TrimStart('\ufeff');
        var data = Engine.Json.DeserializeObject(text) as Dictionary<string, object>;
        if (data == null) throw new IOException("Expected a diagnostic JSON object.");
        return data;
    }

    static void Warn(Report report, string path, Exception error) {
        var warnings = (List<string>)report.Fields["evidenceWarnings"];
        if (warnings.Count < 50) warnings.Add(path + ": " + error.Message);
    }

    static string Save(Report report, string name, byte[] bytes) {
        byte[] payload = report.RedactPrivacy ? PrivacyRedactor.RedactUtf8Bytes(bytes) : bytes;
        File.WriteAllBytes(Engine.Safe(report.DirectoryPath, name), payload);
        return name;
    }

    static void Tail(string source, string target, bool redactPrivacy) {
        using (var input = new FileStream(source, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete)) {
            input.Position = Math.Max(0, input.Length - 1024 * 1024);
            using (var reader = new BinaryReader(input)) {
                byte[] data = reader.ReadBytes(1024 * 1024);
                if (redactPrivacy) data = PrivacyRedactor.RedactUtf8Bytes(data);
                File.WriteAllBytes(target, data);
            }
        }
    }

    static string[] Candidates(string root, string pattern, bool directories, Report report) {
        if (!Directory.Exists(root)) return new string[0];
        try {
            var entries = (directories ? Directory.EnumerateDirectories(root, pattern) : Directory.EnumerateFiles(root, pattern)).Take(2049).ToArray();
            if (entries.Length > 2048) { report.Fields["evidenceSearchLimited"] = true; entries = entries.Take(2048).ToArray(); }
            var ordered = directories ? entries.OrderByDescending(p => p, StringComparer.OrdinalIgnoreCase) : entries.OrderByDescending(p => File.GetLastWriteTimeUtc(p));
            if (entries.Length > 256) report.Fields["evidenceSearchLimited"] = true;
            var safe = new List<string>();
            foreach (string path in ordered.Take(256)) try { safe.Add(Engine.Safe(root, Path.GetFileName(path))); } catch (Exception e) { Warn(report, path, e); }
            return safe.ToArray();
        } catch (Exception e) { Warn(report, root, e); return new string[0]; }
    }

    static string State(Dictionary<string, object> data) {
        string state = Text(data, "trialState");
        if (state != null) return state;
        var events = Get(data, "events") as IEnumerable;
        if (events != null) foreach (object item in events) {
            var entry = item as Dictionary<string, object>;
            if (entry == null) continue;
            if (Text(entry, "kind") == "trial_state") state = Text(entry, "details");
            if (Text(entry, "kind") == "rollback_result") {
                var details = Get(entry, "details") as Dictionary<string, object>;
                if (details != null) state = Object.Equals(Get(details, "complete"), true) ? "transaction_rolled_back" : "rollback_incomplete";
            }
        }
        if (state != null) return state;
        if (Text(data, "action") == "uninstall" && Object.Equals(Get(data, "success"), true)) return "uninstalled";
        return Object.Equals(Get(data, "success"), true) ? "completed" : "failed_or_in_progress";
    }

    static void CurrentReceipt(string exe, Report report) {
        string root = Engine.Root(exe), path = Engine.Safe(root, Engine.ReceiptName);
        report.Fields["installationReceiptState"] = "absent";
        if (!File.Exists(path)) return;
        try {
            byte[] bytes = Read(path, JsonLimit);
            var data = Parse(bytes);
            var receipt = Engine.Json.Deserialize<InstallReceipt>(new UTF8Encoding(false, true).GetString(bytes).TrimStart('\ufeff'));
            if (receipt == null || !Same(receipt.Target, root) || !Same(Engine.ReceiptExecutable(root, receipt), exe)) {
                report.Fields["installationReceiptState"] = "different_target";
                return;
            }
            Save(report, "installation-receipt.json", bytes);
            report.Fields["installationReceipt"] = data;
            Engine.ReadReceipt(root);
            report.Fields["installationReceiptState"] = "present";
        } catch (Exception e) {
            report.Fields["installationReceiptState"] = "invalid_or_unreadable";
            Warn(report, path, e);
        }
    }

    static void Pending(string exe, Report report) {
        string root = Engine.Root(exe), path = Engine.Safe(root, Engine.PendingName);
        report.Fields["pendingTransactionState"] = "absent";
        if (!File.Exists(path)) return;
        try {
            byte[] bytes = Read(path, JsonLimit);
            var data = Parse(bytes);
            string target = Text(data, "Target"), name = Text(data, "ExecutableName");
            if (!Same(target, root) || !Same(Engine.ReceiptExecutable(root, new InstallReceipt { ExecutableName = name }), exe)) {
                report.Fields["pendingTransactionState"] = "different_target";
                return;
            }
            Save(report, "pending-transaction.json", bytes);
            report.Fields["pendingTransaction"] = data;
            report.Fields["pendingTransactionState"] = "present_requires_recovery_validation";
        } catch (Exception e) {
            report.Fields["pendingTransactionState"] = "invalid_or_unreadable";
            Warn(report, path, e);
        }
    }

    static void Backups(string exe, Report report) {
        string root = Engine.Root(exe), folder = Engine.Safe(root, "CSPPlus-backups");
        var results = new List<object>();
        report.Fields["backupReceipts"] = results;
        foreach (string directory in Candidates(folder, "*", true, report)) {
            if (results.Count == 4) break;
            foreach (string name in new[] { "receipt.json", "previous-install-receipt.json" }) try {
                if (results.Count == 4) break;
                string file = Engine.Safe(directory, name);
                if (!File.Exists(file)) continue;
                byte[] bytes = Read(file, JsonLimit);
                Parse(bytes);
                var receipt = Engine.Json.Deserialize<InstallReceipt>(new UTF8Encoding(false, true).GetString(bytes).TrimStart('\ufeff'));
                if (receipt == null || !Same(receipt.Target, root) || !Same(Engine.ReceiptExecutable(root, receipt), exe)) continue;
                string saved = Save(report, "backup-receipt-" + results.Count.ToString("D2") + ".json", bytes);
                results.Add(new { source = file, file = saved, installedUtc = receipt.InstalledUtc, trialPending = receipt.TrialPending, trialFailure = receipt.TrialFailure });
            } catch (Exception e) { Warn(report, directory, e); }
        }
    }

    static void Runtime(string exe, string folder, Report report) {
        var matches = new List<KeyValuePair<string, Dictionary<string, object>>>();
        foreach (string path in Candidates(folder, "runtime-*.json", false, report)) try {
            var data = Parse(Read(path, 16384));
            if (Same(Text(data, "exe"), exe)) matches.Add(new KeyValuePair<string, Dictionary<string, object>>(path, data));
        } catch (Exception e) { Warn(report, path, e); }
        var results = new List<object>();
        report.Fields["startupReceipts"] = results;
        foreach (var match in matches.OrderByDescending(p => Time(Text(p.Value, "utc"))).Take(8)) {
            string saved = Save(report, "startup-receipt-" + results.Count.ToString("D2") + ".json", new UTF8Encoding(false).GetBytes(Engine.Json.Serialize(match.Value)));
            results.Add(new { source = match.Key, file = saved, status = match.Value });
        }
        report.Fields["startupReceiptsNote"] = "Matching executable paths only; these are historical receipts, not proof that this session initialized successfully.";
    }

    static void Related(string exe, IEnumerable<string> roots, Report report) {
        var matches = new List<Operation>();
        var visited = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        string expectedTargetId = PrivacyRedactor.ComputeTargetId(exe);
        foreach (string root in roots.Where(p => !String.IsNullOrWhiteSpace(p)).Distinct(StringComparer.OrdinalIgnoreCase)) {
            foreach (string directory in Candidates(root, "setup-*", true, report)) try {
                if (Same(directory, report.DirectoryPath) || !visited.Add(directory)) continue;
                string file = Engine.Safe(directory, "report.json");
                if (!File.Exists(file)) continue;
                byte[] bytes = Read(file, JsonLimit);
                var data = Parse(bytes);
                string action = Text(data, "action");
                if (action != "install" && action != "trial-monitor" && action != "uninstall") continue;
                string savedTargetId = Text(data, "targetId");
                bool targetMatched = (!String.IsNullOrEmpty(savedTargetId) && !String.IsNullOrEmpty(expectedTargetId) &&
                                      String.Equals(savedTargetId, expectedTargetId, StringComparison.OrdinalIgnoreCase)) ||
                                     Same(Text(data, "target"), exe);
                if (!targetMatched) continue;
                string utc = Text(data, "utcTime");
                matches.Add(new Operation { Directory = directory, Action = action, State = State(data), Utc = utc, Time = Time(utc), Data = data, Bytes = bytes });
                if (matches.Count > 8) matches = matches.OrderByDescending(p => p.Time).ThenByDescending(p => Time(Text(p.Data, "finishedUtc"))).Take(8).ToList();
            } catch (Exception e) { Warn(report, directory, e); }
        }
        var results = new List<object>();
        report.Fields["relatedOperations"] = results;
        foreach (var match in matches.OrderByDescending(p => p.Time).ThenByDescending(p => Time(Text(p.Data, "finishedUtc"))).Take(8)) {
            string prefix = "related-" + results.Count.ToString("D2") + "-" + match.Action;
            string saved = Save(report, prefix + "-report.json", match.Bytes);
            string eventFile = null;
            try {
                string source = Engine.Safe(match.Directory, "events.jsonl");
                if (File.Exists(source)) { eventFile = prefix + "-events.jsonl"; Tail(source, Engine.Safe(report.DirectoryPath, eventFile), report.RedactPrivacy); }
            } catch (Exception e) { Warn(report, match.Directory, e); }
            var summary = new Dictionary<string, object> {
                { "source", match.Directory }, { "file", saved }, { "eventsFile", eventFile },
                { "action", match.Action }, { "utc", match.Utc }, { "state", match.State },
                { "success", Get(match.Data, "success") }, { "message", Get(match.Data, "message") }
            };
            if (results.Count == 0) report.Fields["latestRelatedOperation"] = summary;
            results.Add(summary);
        }
    }

    public static void Collect(string exe, Report report, string[] reportRoots = null, string runtimeRoot = null) {
        if (report.Fields.ContainsKey("evidenceCollected")) return;
        report.Fields["evidenceCollected"] = true;
        report.Fields["evidenceWarnings"] = new List<string>();
        report.Fields["evidenceSearchLimited"] = false;
        report.Fields["evidenceCapturedUtc"] = DateTime.UtcNow.ToString("o");
        string local = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "CSPPlus");
        CurrentReceipt(exe, report);
        Pending(exe, report);
        Backups(exe, report);
        Runtime(exe, runtimeRoot ?? Path.Combine(local, "runtime"), report);
        Related(exe, reportRoots ?? new[] { Path.GetDirectoryName(report.DirectoryPath), Path.Combine(local, "reports"), Path.Combine(Path.GetTempPath(), "CSPPlus-reports") }, report);
        report.Fields["evidenceNote"] = "Only bounded diagnostic JSON and log snapshots are included. A missing component is not proof of rollback.";
    }

    public static string Summary(Report report) {
        var text = new StringBuilder(SetupLang.T("诊断报告已生成。\r\n兼容性：", "Diagnostic report generated.\r\nCompatibility: "));
        text.Append(Object.Equals(Get(report.Fields, "exactHostMatch"), true)
            ? SetupLang.T("支持当前主程序。", "This host application is supported.")
            : SetupLang.T("不支持当前主程序。", "This host application is not supported."));
        string state = Text(report.Fields, "componentState");
        text.Append(SetupLang.T("\r\n组件状态：", "\r\nComponent status: "));
        text.Append(state == "absent"
            ? SetupLang.T("未检测到组件；仅凭这一点无法判断是未安装还是已回滚。", "No components detected; presence alone cannot distinguish uninstalled from rolled back.")
            : state == "matches_release"
            ? SetupLang.T("组件文件完全匹配此发行版（含笔刷优化与多版本配置）。", "All component files match this release (including brush optimization and runtime profiles).")
            : SetupLang.T("部分组件缺失或与此发行版不同，详见文件校验。", "Some component files are missing or differ from this release; see file verification details."));
        if (Text(report.Fields, "pendingTransactionState") != "absent" && Get(report.Fields, "pendingTransactionState") != null)
            text.Append(SetupLang.T(
                "\r\n存在待核验的未完成安装事务；请保留备份并退出程序后运行安装或卸载以恢复。",
                "\r\nAn unfinished installation transaction was found; keep backups, close the host application, and run Install or Uninstall to recover."));
        var latest = Get(report.Fields, "latestRelatedOperation") as Dictionary<string, object>;
        text.Append(SetupLang.T("\r\n最近安装/恢复记录：", "\r\nLatest install/recovery record: "));
        if (latest == null) {
            text.Append(SetupLang.T("未找到。", "None found."));
        } else {
            string outcome = Text(latest, "state");
            string description = outcome == "rolled_back" ? SetupLang.T("试装失败后已回滚", "Rolled back after trial startup failure")
                : outcome == "waiting_for_exit" ? SetupLang.T("等待程序退出后回滚", "Waiting for host application to exit before rollback")
                : outcome == "transaction_rolled_back" ? SetupLang.T("失败事务已回滚", "Failed transaction rolled back")
                : outcome == "rollback_incomplete" ? SetupLang.T("回滚未完成", "Rollback incomplete")
                : outcome == "uninstalled" ? SetupLang.T("已卸载并恢复", "Uninstalled and restored")
                : outcome == "verified" ? SetupLang.T("初始化验证通过", "Startup verification passed")
                : outcome == "verified_degraded" ? SetupLang.T("核心初始化通过（部分可选模块降级）", "Core startup passed (optional modules degraded)")
                : outcome == "exited_early_retry" ? SetupLang.T("已收到就绪回执但提前退出，待下次启动完成验证", "Ready receipt seen before early exit; pending next launch verification")
                : outcome == "expired_unverified" ? SetupLang.T("2 小时监测到期未收到回执（未验证）", "2-hour monitor expired without receipt (unverified)")
                : outcome == "completed" ? SetupLang.T("操作完成，需核对后续初始化记录", "Completed; check subsequent startup logs")
                : SetupLang.T("失败或尚未完成", "Failed or incomplete");
            text.Append(description + SetupLang.T("（历史报告记载，详见关联记录）。", " (from historical logs; see linked records)."));
        }
        if (report.RedactPrivacy)
            text.Append(SetupLang.T("\r\n隐私保护：导出报告已默认脱敏用户名与用户目录路径。", "\r\nPrivacy: Usernames and user-profile paths were redacted by default."));
        var warnings = Get(report.Fields, "evidenceWarnings") as List<string>;
        if ((warnings != null && warnings.Count > 0) || Object.Equals(Get(report.Fields, "evidenceSearchLimited"), true))
            text.Append(SetupLang.T(
                "\r\n部分诊断文件无法读取或搜索达到范围限制，详情已记录。",
                "\r\nSome diagnostic files could not be read or the scan limit was reached; details were recorded."));
        report.Fields["diagnosticSummary"] = text.ToString();
        return text.ToString();
    }
}
