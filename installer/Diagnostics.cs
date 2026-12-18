using System;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Collections.Generic;
using System.Diagnostics;
using System.Text;

public class Report {
    public string DirectoryPath;
    public string ArchivePath { get; private set; }
    public Dictionary<string, object> Fields = new Dictionary<string, object>();
    public List<object> Events = new List<object>();
    readonly string id, root;
    readonly bool explicitOutput, archiveOnSuccess;

#if TEST
    internal static string TestDefaultRoot;
    internal static Action<Report> TestBeforeArchive;
#endif

    public Report(string action, string exe, string output) {
        id = "setup-" + DateTime.UtcNow.ToString("yyyyMMddTHHmmssZ") + "-" + Guid.NewGuid().ToString("N");
        explicitOutput = !String.IsNullOrEmpty(output);
        root = explicitOutput ? Path.GetFullPath(output)
            : Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "CSPPlus", "reports");
#if TEST
        if (!explicitOutput && !String.IsNullOrEmpty(TestDefaultRoot)) root = TestDefaultRoot;
#endif
        archiveOnSuccess = action == "report" || (explicitOutput && action != "trial-monitor");
        if (explicitOutput || (action != "discover" && action != "check")) EnsurePersisted();
        Fields["schema"] = 3;
        Fields["release"] = PackageIdentity.Release;
        Fields["action"] = action;
        Fields["target"] = exe;
        Fields["utcTime"] = DateTime.UtcNow.ToString("o");
        Fields["os"] = Environment.OSVersion.ToString();
        Fields["is64BitOS"] = Environment.Is64BitOperatingSystem;
        Fields["isAdministrator"] = Engine.IsAdministrator();
        Fields["clr"] = Environment.Version.ToString();
        Fields["nativeFunctionalVerification"] = "pending";
        Fields["events"] = Events;
        Event("begin", action);
    }

    void CreateAt(string parent) {
        string directory = Engine.Safe(parent, id);
        Directory.CreateDirectory(directory);
        var text = new StringBuilder();
        foreach (var e in Events) text.Append(Engine.Json.Serialize(e)).Append(Environment.NewLine);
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
        try { File.AppendAllText(Path.Combine(DirectoryPath, "events.jsonl"), Engine.Json.Serialize(e) + Environment.NewLine, new UTF8Encoding(false)); }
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
        Engine.WriteJson(Path.Combine(DirectoryPath, "report.json"), Fields);
        if (success && !archiveOnSuccess) return;
#if TEST
        if (TestBeforeArchive != null) TestBeforeArchive(this);
#endif
        string text = "Tool PLUS（清漆层）安装 / 兼容性报告\r\n结果：" + (success ? "操作完成" : "失败") +
            "\r\n发行版：" + PackageIdentity.Release +
            "\r\n操作：" + Fields["action"] +
            "\r\n目标：" + Fields["target"] + "\r\n" + message +
            "\r\n\r\n详细信息见 report.json 和 events.jsonl。\r\n文件安装通过不等于原生交互实测通过；未知版本不会自动适配。\r\n报告可能包含本机路径、版本和进程号；不包含作品或主程序，也不会上传。\r\n";
        File.WriteAllText(Path.Combine(DirectoryPath, "报告.txt"), text, new UTF8Encoding(true));
        string zip = DirectoryPath + ".zip", temporary = zip + ".tmp-" + Guid.NewGuid().ToString("N");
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
            if (s.Length < 64 || r.ReadUInt16() != 0x5a4d) throw new Exception("非 PE 可执行文件。");
            s.Position = 0x3c;
            int pe = r.ReadInt32();
            if (pe < 64 || (long)pe + 24 > s.Length) throw new Exception("PE 头越界。");
            s.Position = pe;
            if (r.ReadUInt32() != 0x4550) throw new Exception("无效 PE 签名。");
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
            if (count > 96 || section + count * 40L > s.Length) throw new Exception("PE 节表越界。");
            var sections = new List<object>();
            for (int i = 0; i < count; i++) {
                s.Position = section + 40 * i;
                string name = Encoding.ASCII.GetString(r.ReadBytes(8)).TrimEnd('\0');
                uint virtualSize = r.ReadUInt32(), rva = r.ReadUInt32(), size = r.ReadUInt32(), raw = r.ReadUInt32();
                if (size != 0 && (long)raw + size > s.Length) throw new Exception("PE 节数据越界：" + name);
                sections.Add(new { name = name, rva = rva, virtualSize = virtualSize, rawOffset = raw, rawSize = size });
            }
            return new { machine = "0x" + machine.ToString("x4"), timestamp = timestamp, sections = sections };
        }
    }

    public static void Inspect(string exe, Report report) {
        string root = Engine.Root(exe);
        var info = FileVersionInfo.GetVersionInfo(exe);
        report.Fields["fileVersion"] = info.FileVersion;
        report.Fields["productVersion"] = info.ProductVersion;
        report.Fields["exeBytes"] = new FileInfo(exe).Length;
        string hash = Engine.HashFile(exe);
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
        report.Fields["targetWritable"] = Engine.CanWriteDirectory(root);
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

    static void Tail(string source, string destination) {
        using (var s = new FileStream(source, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete)) {
            long size = Math.Min(s.Length, 1024 * 1024);
            s.Position = s.Length - size;
            var b = new byte[(int)size];
            int offset = 0, n;
            while (offset < b.Length && (n = s.Read(b, offset, b.Length - offset)) > 0) offset += n;
            using (var f = File.Create(destination)) f.Write(b, 0, offset);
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
                    Tail(p.Value, Path.Combine(report.DirectoryPath, p.Key));
                    report.Event("runtime_log_tail", new { name = p.Key, source = p.Value, lastWriteUtc = File.GetLastWriteTimeUtc(p.Value).ToString("o"), maxBytes = 1024 * 1024 });
                } else {
                    report.Event("runtime_log_missing", p.Key);
                }
            } catch (Exception e) {
                report.Event("runtime_log_unreadable", new { name = p.Key, error = e.Message });
            }
        report.Fields["runtimeLogsNote"] = "Log tails may include earlier sessions or other installations; presence alone does not verify current startup.";
    }
}
