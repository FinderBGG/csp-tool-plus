using System;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Collections.Generic;
using System.Diagnostics;
using System.Text;
using System.Text.RegularExpressions;

// S07: Default O(N) non-backtracking privacy redactor for exported diagnostic JSON, summaries, and log tails.
public static class PrivacyRedactor {
    static readonly TimeSpan RegexTimeout = TimeSpan.FromMilliseconds(250);
    // Anchored strictly on drive letter + "Users" separator; bounded username length eliminates backtracking.
    static readonly Regex UserPathRegex = new Regex(
        @"(?i)([A-Z]:(?:\\\\|\\|\\/|/)Users(?:\\\\|\\|\\/|/))([^\\/\r\n""']{1,128})",
        RegexOptions.Compiled, RegexTimeout);
    // Disjoint UNC matchers (JSON-escaped \\\\, raw \\, and forward // excluding protocol://).
    static readonly Regex UncJsonRegex = new Regex(
        @"(?<![A-Za-z0-9:\\])(\\\\\\\\)([A-Za-z0-9._\-\u0080-\uFFFF]{1,128})(\\\\)([^\\/\r\n""'<>|]{1,128})",
        RegexOptions.Compiled, RegexTimeout);
    static readonly Regex UncRawRegex = new Regex(
        @"(?<![A-Za-z0-9:\\])(\\\\)([A-Za-z0-9._\-\u0080-\uFFFF]{1,128})(\\)([^\\/\r\n""'<>|]{1,128})",
        RegexOptions.Compiled, RegexTimeout);
    static readonly Regex UncForwardRegex = new Regex(
        @"(?<![A-Za-z0-9:/])(//)([A-Za-z0-9._\-\u0080-\uFFFF]{1,128})(/)([^\\/\r\n""'<>|]{1,128})",
        RegexOptions.Compiled, RegexTimeout);
    // Anchored on literal '.' + artwork extension ONLY (zero backtracking on non-matching text).
    static readonly Regex ProjectExtRegex = new Regex(
        @"(?i)\.(?:clip|lip|cmc|psd|psb|xcf|png|jpe?g|tiff?|bmp|webp)(?=$|[\s""'\\/,;)\]}])",
        RegexOptions.Compiled, RegexTimeout);

    static bool IsProjectStemDelimiter(char c) {
        return c == '\\' || c == '/' || c == '"' || c == '\'' || c == '<' || c == '>' ||
               c == '|' || c == ':' || c == ';' || c == ',' || c == '(' || c == '[' ||
               c == '{' || Char.IsWhiteSpace(c);
    }

    static string RedactProjectFilenames(string input) {
        if (String.IsNullOrEmpty(input) || input.IndexOf('.') < 0) return input;
        var matches = ProjectExtRegex.Matches(input);
        if (matches.Count == 0) return input;
        var sb = new StringBuilder(input.Length);
        int cursor = 0;
        foreach (Match m in matches) {
            int dot = m.Index;
            if (dot < cursor) continue;
            int stemStart = dot;
            int limit = Math.Max(cursor, dot - 256);
            while (stemStart > limit && !IsProjectStemDelimiter(input[stemStart - 1])) {
                stemStart--;
            }
            if (stemStart < dot) {
                sb.Append(input, cursor, stemStart - cursor);
                sb.Append("<PROJECT>");
                sb.Append(input, dot, m.Length);
                cursor = dot + m.Length;
            }
        }
        if (cursor == 0) return input;
        sb.Append(input, cursor, input.Length - cursor);
        return sb.ToString();
    }

    public static string ComputeTargetId(string exe) {
        if (String.IsNullOrWhiteSpace(exe)) return null;
        try {
            string norm = Path.GetFullPath(exe.Trim().Trim('"')).TrimEnd('\\', '/').ToUpperInvariant();
            return "tgt-" + Engine.Hash(Encoding.UTF8.GetBytes(norm)).Substring(0, 16);
        } catch {
            return "tgt-" + Engine.Hash(Encoding.UTF8.GetBytes(exe.Trim().ToUpperInvariant())).Substring(0, 16);
        }
    }

    public static string RedactText(string input) {
        if (String.IsNullOrEmpty(input)) return input;
        string result = input;
        if (result.IndexOf("Users", StringComparison.OrdinalIgnoreCase) >= 0) {
            result = UserPathRegex.Replace(result, "$1<REDACTED>");
        }
        if (result.IndexOf("\\\\\\\\", StringComparison.Ordinal) >= 0) {
            result = UncJsonRegex.Replace(result, "$1<UNC_HOST>$3<UNC_SHARE>");
        }
        if (result.IndexOf("\\\\", StringComparison.Ordinal) >= 0) {
            result = UncRawRegex.Replace(result, "$1<UNC_HOST>$3<UNC_SHARE>");
        }
        if (result.IndexOf("//", StringComparison.Ordinal) >= 0) {
            result = UncForwardRegex.Replace(result, "$1<UNC_HOST>$3<UNC_SHARE>");
        }
        result = RedactProjectFilenames(result);
        try {
            string profile = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
            if (!String.IsNullOrEmpty(profile) && profile.Length >= 4) {
                result = ReplaceIgnoreCase(result, profile, @"<USERPROFILE>");
                result = ReplaceIgnoreCase(result, profile.Replace("\\", "\\\\"), @"<USERPROFILE>");
                result = ReplaceIgnoreCase(result, profile.Replace("\\", "/"), @"<USERPROFILE>");
            }
            string user = Environment.UserName;
            if (!String.IsNullOrEmpty(user) && user.Length >= 3) {
                result = ReplaceIgnoreCase(result, "\\" + user + "\\", "\\<REDACTED>\\");
                result = ReplaceIgnoreCase(result, "\\\\" + user + "\\\\", "\\\\<REDACTED>\\\\");
                result = ReplaceIgnoreCase(result, "/" + user + "/", "/<REDACTED>/");
            }
            string machine = Environment.MachineName;
            if (!String.IsNullOrEmpty(machine) && machine.Length >= 4) {
                result = ReplaceIgnoreCase(result, "\\\\" + machine + "\\", "\\\\<UNC_HOST>\\");
                result = ReplaceIgnoreCase(result, "//" + machine + "/", "//<UNC_HOST>/");
            }
        } catch { }
        return result;
    }

    static string ReplaceIgnoreCase(string source, string oldValue, string newValue) {
        if (String.IsNullOrEmpty(source) || String.IsNullOrEmpty(oldValue)) return source;
        int idx = source.IndexOf(oldValue, StringComparison.OrdinalIgnoreCase);
        if (idx < 0) return source;
        var sb = new StringBuilder(source.Length);
        int pos = 0;
        while (idx >= 0) {
            sb.Append(source, pos, idx - pos);
            sb.Append(newValue);
            pos = idx + oldValue.Length;
            idx = source.IndexOf(oldValue, pos, StringComparison.OrdinalIgnoreCase);
        }
        sb.Append(source, pos, source.Length - pos);
        return sb.ToString();
    }

    public static byte[] RedactUtf8Bytes(byte[] raw) {
        if (raw == null || raw.Length == 0) return raw;
        string text = Encoding.UTF8.GetString(raw);
        string redacted = RedactText(text);
        return new UTF8Encoding(false).GetBytes(redacted);
    }
}

public class Report {
    public string DirectoryPath;
    public string ArchivePath { get; private set; }
    public Dictionary<string, object> Fields = new Dictionary<string, object>();
    public List<object> Events = new List<object>();
    public bool RedactPrivacy { get; set; }
    public string RawTarget { get; private set; }
    readonly string id, root;
    readonly bool explicitOutput, archiveOnSuccess;

#if TEST
#pragma warning disable 0649
    internal static string TestDefaultRoot;
    internal static Action<Report> TestBeforeArchive;
#pragma warning restore 0649
#endif

    public Report(string action, string exe, string output, bool redactPrivacy = true) {
        RedactPrivacy = redactPrivacy;
        id = "setup-" + DateTime.UtcNow.ToString("yyyyMMddTHHmmssZ") + "-" + Guid.NewGuid().ToString("N");
        explicitOutput = !String.IsNullOrEmpty(output);
        root = explicitOutput ? Path.GetFullPath(output)
            : Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "CSPPlus", "reports");
#if TEST
        if (!explicitOutput && !String.IsNullOrEmpty(TestDefaultRoot)) root = TestDefaultRoot;
#endif
        archiveOnSuccess = action == "report" || (explicitOutput && action != "trial-monitor");
        if (explicitOutput || (action != "discover" && action != "check")) EnsurePersisted();
        Fields["schema"] = 4;
        Fields["release"] = PackageIdentity.Release;
        Fields["packageVersion"] = PackageIdentity.Version;
        Fields["hostProductVersion"] = null;
        Fields["action"] = action;
        SetTarget(exe);
        Fields["privacyRedacted"] = redactPrivacy;
        Fields["utcTime"] = DateTime.UtcNow.ToString("o");
        Fields["os"] = Environment.OSVersion.ToString();
        Fields["is64BitOS"] = Environment.Is64BitOperatingSystem;
        Fields["isAdministrator"] = Engine.IsAdministrator();
        Fields["clr"] = Environment.Version.ToString();
        Fields["nativeFunctionalVerification"] = "pending";
        Fields["events"] = Events;
        Event("begin", action);
    }

    public void SetTarget(string exe) {
        RawTarget = exe;
        Fields["targetId"] = PrivacyRedactor.ComputeTargetId(exe);
        Fields["target"] = MaybeRedact(exe);
    }

    string MaybeRedact(string text) {
        return RedactPrivacy ? PrivacyRedactor.RedactText(text) : text;
    }

    void CreateAt(string parent) {
        string directory = Engine.Safe(parent, id);
        Directory.CreateDirectory(directory);
        var text = new StringBuilder();
        foreach (var e in Events) text.Append(MaybeRedact(Engine.Json.Serialize(e))).Append(Environment.NewLine);
        File.WriteAllText(Path.Combine(directory, "events.jsonl"), text.ToString(), new UTF8Encoding(false));
        DirectoryPath = directory;
    }

    void EnsurePersisted() {
        if (DirectoryPath != null) return;
        try { CreateAt(root); } catch {
            if (explicitOutput) throw;
            CreateAt(Path.Combine(Path.GetTempPath(), "CSPPlus-reports"));
        }
    }

    public void Event(string kind, object value) {
        var e = new { utc = DateTime.UtcNow.ToString("o"), kind = kind, details = value };
        Events.Add(e);
        if (DirectoryPath == null) return;
        try { File.AppendAllText(Path.Combine(DirectoryPath, "events.jsonl"), MaybeRedact(Engine.Json.Serialize(e)) + Environment.NewLine, new UTF8Encoding(false)); }
        catch (Exception error) { Fields["logWriteError"] = error.Message; }
    }

    public void Finish(bool success, string message) {
        ArchivePath = null;
        Fields["success"] = success;
        Fields["message"] = message;
        Fields["finishedUtc"] = DateTime.UtcNow.ToString("o");
        Event(success ? "complete" : "failed", message);
        if (!success) EnsurePersisted();
        if (DirectoryPath == null) return;
        string reportJson = Engine.Json.Serialize(Fields);
        if (RedactPrivacy) reportJson = PrivacyRedactor.RedactText(reportJson);
        File.WriteAllText(Path.Combine(DirectoryPath, "report.json"), reportJson, new UTF8Encoding(false));
        if (success && !archiveOnSuccess) return;
#if TEST
        if (TestBeforeArchive != null) TestBeforeArchive(this);
#endif
        string targetDisplay = MaybeRedact(Convert.ToString(Fields["target"]) ?? "");
        string msgDisplay = MaybeRedact(message ?? "");
        string privacyNote = RedactPrivacy
            ? SetupLang.T(
                "本诊断包已默认脱敏常见用户目录名、UNC 共享路径及作品文件名（可使用 --full-unredacted 导出完整版）；仍建议在对外分享前人工复核是否残留自定义目录或敏感名称。绝不包含作品或主程序，也不会自动上传。\r\n",
                "Common user profile names, UNC share names, and artwork filenames were redacted by default (use --full-unredacted for an unredacted copy); still review for custom folder names before sharing externally. Never includes artwork or executables and is never uploaded.\r\n")
            : SetupLang.T(
                "注意：本次导出为完整未脱敏诊断包，可能包含本机路径、用户名与进程号；分享前请自行检查。\r\n",
                "Note: This is a full unredacted report and may contain local paths, usernames, and PIDs; review before sharing.\r\n");

        string text = SetupLang.IsEnglish
            ? "CSP Tool PLUS Installation / Compatibility Report\r\nResult: " + (success ? "Completed" : "Failed") +
              "\r\nRelease: " + PackageIdentity.Release +
              "\r\nAction: " + Fields["action"] +
              "\r\nTarget: " + targetDisplay + "\r\n" + msgDisplay +
              "\r\n\r\nSee report.json and events.jsonl for full details.\r\nFile installation alone does not verify runtime interaction; unsupported host versions are not auto-patched.\r\n" + privacyNote
            : "Tool PLUS（清漆层）安装 / 兼容性报告\r\n结果：" + (success ? "操作完成" : "失败") +
              "\r\n发行版：" + PackageIdentity.Release +
              "\r\n操作：" + Fields["action"] +
              "\r\n目标：" + targetDisplay + "\r\n" + msgDisplay +
              "\r\n\r\n详细信息见 report.json 和 events.jsonl。\r\n文件安装通过不等于原生交互实测通过；未知版本不会自动适配。\r\n" + privacyNote;
        File.WriteAllText(Path.Combine(DirectoryPath, SetupLang.IsEnglish ? "report-summary.txt" : "报告.txt"), text, new UTF8Encoding(true));
        string zip = DirectoryPath + ".zip", temporary = zip + ".tmp-" + Guid.NewGuid().ToString("N").Substring(0, 8);
        ArchivePath = null;
        try {
            using (var f = new FileStream(temporary, FileMode.CreateNew, FileAccess.Write))
            using (var z = new ZipArchive(f, ZipArchiveMode.Create))
                foreach (var p in Directory.GetFiles(DirectoryPath))
                    z.CreateEntryFromFile(p, Path.GetFileName(p), CompressionLevel.Optimal);
            if (File.Exists(zip)) File.Replace(temporary, zip, null);
            else File.Move(temporary, zip);
            ArchivePath = zip;
        } finally {
            try { if (File.Exists(temporary)) File.Delete(temporary); } catch { }
        }
    }
}

public static class Diagnostics {
    public static ushort Machine(string path) {
        using (var s = File.OpenRead(path))
        using (var r = new BinaryReader(s)) {
            if (s.Length < 64 || r.ReadUInt16() != 0x5a4d) throw new Exception(SetupLang.T("非 PE 可执行文件。", "Not a valid PE executable."));
            s.Position = 0x3c;
            int pe = r.ReadInt32();
            if (pe < 64 || (long)pe + 24 > s.Length) throw new Exception(SetupLang.T("PE 头越界。", "PE header out of range."));
            s.Position = pe;
            if (r.ReadUInt32() != 0x4550) throw new Exception(SetupLang.T("无效 PE 签名。", "Invalid PE signature."));
            return r.ReadUInt16();
        }
    }

    public static object Pe(string path) {
        using (var s = File.OpenRead(path))
        using (var r = new BinaryReader(s)) {
            ushort machine = Machine(path);
            s.Position = 0x3c;
            int pe = r.ReadInt32();
            s.Position = pe + 6;
            int count = r.ReadUInt16();
            uint timestamp = r.ReadUInt32();
            s.Position = pe + 20;
            int optional = r.ReadUInt16();
            long section = (long)pe + 24 + optional;
            if (count > 96 || section + count * 40L > s.Length) throw new Exception(SetupLang.T("PE 节表越界。", "PE section table out of range."));
            var sections = new List<object>();
            for (int i = 0; i < count; i++) {
                s.Position = section + 40 * i;
                string name = Encoding.ASCII.GetString(r.ReadBytes(8)).TrimEnd('\0');
                uint virtualSize = r.ReadUInt32(), rva = r.ReadUInt32(), size = r.ReadUInt32(), raw = r.ReadUInt32();
                if (size != 0 && (long)raw + size > s.Length) throw new Exception(SetupLang.T("PE 节数据越界：", "PE section data out of range: ") + name);
                sections.Add(new { name = name, rva = rva, virtualSize = virtualSize, rawOffset = raw, rawSize = size });
            }
            return new { machine = "0x" + machine.ToString("x4"), timestamp = timestamp, sections = sections };
        }
    }

    public static void Inspect(string exe, Report report, string precomputedHostHash = null) {
        string root = Engine.Root(exe);
        var info = FileVersionInfo.GetVersionInfo(exe);
        report.Fields["fileVersion"] = info.FileVersion;
        report.Fields["hostFileVersion"] = info.FileVersion;
        report.Fields["hostProductVersion"] = info.ProductVersion;
        report.Fields["exeBytes"] = new FileInfo(exe).Length;
        string hash = !String.IsNullOrEmpty(precomputedHostHash) ? precomputedHostHash : Engine.HashFile(exe);
        report.Fields["exeSha256"] = hash;
        report.Fields["supportedHostSha256List"] = Engine.Manifest.Profiles.Keys.OrderBy(k => k, StringComparer.Ordinal).ToArray();
        report.Fields["exactHostMatch"] = Engine.KnownHost(hash);
        var profile = Engine.Profile(hash);
        report.Fields["hostCompatibility"] = profile != null && profile.Experimental ? "candidate_profile"
            : profile != null ? "validated_host" : "unadapted_host";
        report.Fields["selectedProfileDisplayName"] = profile != null ? profile.DisplayName : null;
        report.Fields["selectedProfileVersion"] = profile != null ? profile.Version : null;
        report.Fields["selectedProfileFamily"] = profile != null ? profile.Family : null;
        report.Fields["selectedProfilePacked"] = profile != null && profile.IsPacked;
        report.Fields["selectedProfileRevision"] = profile != null ? profile.ProfileRevision : 0;
        string writeErr;
        WriteAccessState writeState = Engine.CheckDirectoryWriteAccess(root, out writeErr);
        report.Fields["targetWritable"] = writeState == WriteAccessState.Writable;
        report.Fields["targetWriteAccessState"] = writeState.ToString();
        if (!String.IsNullOrEmpty(writeErr)) report.Fields["targetWriteAccessError"] = writeErr;
        report.Fields["pe"] = Pe(exe);

        var files = new Dictionary<string, object>();
        foreach (string name in Engine.Names)
            try { files[name] = Engine.ExistingHash(Engine.Safe(root, name)); }
            catch (Exception e) { files[name] = new { error = e.Message }; }
        var expected = Engine.ExpectedFiles(hash);
        report.Fields["installedFiles"] = files;
        report.Fields["expectedFiles"] = expected;
        report.Fields["componentMismatches"] = Engine.Names.Where(n => !(files[n] is string) || ((string)files[n]) != expected[n]).ToArray();
        report.Fields["componentState"] = Engine.Names.All(n => files[n] == null) ? "absent"
            : ((string[])report.Fields["componentMismatches"]).Length == 0 ? "matches_release" : "incomplete_or_different";

        var deps = new Dictionary<string, object>();
        foreach (string name in new[] { "msvcp140.dll", "vcruntime140.dll", "vcruntime140_1.dll" }) {
            string local = Engine.Safe(root, name), system = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.System), name);
            string candidate = File.Exists(local) ? local : system;
            try { deps[name] = new { path = candidate, exists = File.Exists(candidate), machine = File.Exists(candidate) ? Machine(candidate).ToString("x4") : null }; }
            catch (Exception e) { deps[name] = new { error = e.Message }; }
        }
        report.Fields["dependencies"] = deps;

        var processes = new List<object>();
        foreach (var process in TargetProcesses.Observe(exe)) {
            try {
                string path = process.Executable;
                var modules = new List<object>();
                if (process.IsTarget)
                    using (var p = Process.GetProcessById(process.Pid))
                        foreach (ProcessModule m in p.Modules)
                            if (Engine.CoreComponentNames.Any(n => String.Equals(Path.GetFileName(n), m.ModuleName, StringComparison.OrdinalIgnoreCase)))
                                modules.Add(new { name = m.ModuleName, path = m.FileName });
                processes.Add(new { pid = process.Pid, path = path, isTarget = process.IsTarget, blocksTarget = process.BlocksTarget, error = process.Error, modules = modules });
            } catch (Exception e) {
                processes.Add(new { pid = process.Pid, error = e.Message });
            }
        }
        report.Fields["processes"] = processes;
    }

    static void Tail(string source, string destination, bool redactPrivacy) {
        using (var s = new FileStream(source, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete)) {
            long size = Math.Min(s.Length, 1024 * 1024);
            s.Position = s.Length - size;
            var b = new byte[(int)size];
            int offset = 0, n;
            while (offset < b.Length && (n = s.Read(b, offset, b.Length - offset)) > 0) offset += n;
            if (offset < b.Length) Array.Resize(ref b, offset);
            if (redactPrivacy) b = PrivacyRedactor.RedactUtf8Bytes(b);
            File.WriteAllBytes(destination, b);
        }
    }

    public static void RuntimeLogs(string exe, Report report) {
        if (report.Fields.ContainsKey("runtimeLogsCollected")) return;
        report.Fields["runtimeLogsCollected"] = true;
        string root = Engine.Root(exe);
        string localAppData = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        var paths = new Dictionary<string, string> {
            { "core-repair.log", Path.Combine(localAppData, "CSPPlus", "logs", "core-repair.log") },
            { "crash-guard.ini", Path.Combine(localAppData, "CSPPlus", "crash-guard.ini") },
            { "brushlab-runtime.log", Path.Combine(localAppData, "CSPBrushLab", "logs", "runtime.log") },
            { "CSPMOD-idle.log", Engine.Safe(root, "CSPMOD-idle.log") },
            { "CSPMOD-compat.log", Engine.Safe(root, "CSPMOD-compat.log") }
        };
        string vhsvLogs = Path.Combine(localAppData, "CSPPlus", "logs");
        try {
            if (Directory.Exists(vhsvLogs))
                foreach (var file in new DirectoryInfo(vhsvLogs).EnumerateFiles("vhsv-*.jsonl").OrderByDescending(f => f.LastWriteTimeUtc).Take(2))
                    paths[file.Name] = file.FullName;
        } catch (Exception e) {
            report.Event("vhsv_log_enumeration_failed", e.Message);
        }
        foreach (var p in paths)
            try {
                if (File.Exists(p.Value)) {
                    Tail(p.Value, Path.Combine(report.DirectoryPath, p.Key), report.RedactPrivacy);
                    report.Event("runtime_log_tail", new { name = p.Key, source = p.Value, lastWriteUtc = File.GetLastWriteTimeUtc(p.Value).ToString("o"), maxBytes = 1024 * 1024, redacted = report.RedactPrivacy });
                } else {
                    report.Event("runtime_log_missing", p.Key);
                }
            } catch (Exception e) {
                report.Event("runtime_log_unreadable", new { name = p.Key, error = e.Message });
            }
        report.Fields["runtimeLogsNote"] = "Log tails may include earlier sessions or other installations; presence alone does not verify current startup.";
    }
}
