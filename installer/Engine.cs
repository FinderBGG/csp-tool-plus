using System;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Collections.Generic;
using System.Diagnostics;
using System.Reflection;
using System.Security.Cryptography;
using System.Security.Principal;
using System.Text;
using System.Web.Script.Serialization;
using System.Threading;

public class PayloadProfile {
    public string DisplayName;
    public string Family;
    public string Version;
    public bool IsPacked;
    public int ProfileRevision;
    public string ProfileFile;
    public string ProfileHash;
    public int ModulesTotal;
    public int ModulesVerified;
    public bool Experimental;
}

public class PayloadManifest {
    public int SchemaVersion;
    public int PluginAbiVersion;
    public string Release;
    public string Version;
    public bool IncludesBrushLab;
    public Dictionary<string, string> Files;
    public string ProfilesIndex;
    public string ProfilesIndexHash;
    public Dictionary<string, PayloadProfile> Profiles;
    public Dictionary<string, string> Aliases;
}

public class SavedFile {
    public string Name;
    public string Before;
    public string After;
    public bool PreserveOnUninstall;
}

public class InstallReceipt {
    public string Target;
    public string Backup;
    public string HostHash;
    public List<SavedFile> Files;
    public string ExecutableName;
    public string OriginalExecutableHash;
    public string InstalledUtc;
    public bool TrialPending;
    public string TrialFailure;
    public string InstallationId;
}

public class PendingTransaction {
    public int Schema;
    public string Id, Target, Backup, ExecutableName, HostHash, BeforeReceiptHash, AfterReceiptHash;
    public List<SavedFile> Files;
}

public static class Engine {
    public const string ReceiptName = "CSPPlus-install.json";
    public const string PendingName = "CSPPlus-pending.json";
    public const string SettingsName = "CSPMOD-Idle.ini";
    public const string LegacyAddressTableName = "CSPAddrTable.json";
    public const string ProfilesIndexPath = "profiles/index.json";

    // Default settings aligned with the verified CSP 5.2.0 active preference profile.
    static readonly byte[] DefaultSettings = Encoding.Unicode.GetPreamble().Concat(Encoding.Unicode.GetBytes(
        "[WorkTime]\r\n" +
        "Enabled=0\r\n" +
        "[Display]\r\n" +
        "CustomFormatEnabled=0\r\n" +
        "DurationFormat=\"H 小时 mm 分 ss 秒\"\r\n" +
        "ShowSeconds=0\r\n" +
        "[BatchEffects]\r\n" +
        "DetailedHistory=0\r\n" +
        "[History]\r\n" +
        "SkipCanvasRotateFlip=0\r\n" +
        "[BrushOptimize]\r\n" +
        "Enabled=1\r\n" +
        "Catchup=0\r\n" +
        "CatchupShowPath=1\r\n" +
        "TipCursor=1\r\n" +
        "OwnedCpu=1\r\n" +
        "DrawingOpt=1\r\n" +
        "RegionTail=1\r\n" +
        "HoverDedup=1\r\n" +
        "Pacing=1\r\n" +
        "DragOpt=1\r\n" +
        "PreviewQueue=1\r\n" +
        "VramMipmap=2\r\n" +
        "[LayerLabel]\r\n" +
        "Enabled=0\r\n" +
        "Row1=name\r\n" +
        "Row2=opacity,blend\r\n" +
        "Row3=\r\n" +
        "Visible=name,opacity,blend\r\n" +
        "Separator=0\r\n" +
        "HideOpacity100=0\r\n" +
        "HideNormalBlend=0\r\n" +
        "[CanvasFlip]\r\n" +
        "FlipAroundBrush=0\r\n" +
        "Enabled=1\r\n" +
        "[ScrollbarHide]\r\n" +
        "HiddenPalettes=笔刷尺寸\r\n" +
        "Enabled=1\r\n" +
        "[BrushSizeHud]\r\n" +
        "Enabled=1\r\n" +
        "ItemsMask=7\r\n" +
        "OffsetX=28\r\n" +
        "OffsetY=28\r\n" +
        "Anchor=2\r\n" +
        "TriggerMods=3\r\n" +
        "TipColorPreview=1\r\n" +
        "[NavigatorPreview]\r\n" +
        "Enabled=1\r\n" +
        "Grayscale=0\r\n" +
        "ColorProfile=0\r\n" +
        "LiveRefreshFps=15\r\n" +
        "[SearchBoxPopup]\r\n" +
        "Enabled=1\r\n" +
        "AlwaysPopup=0\r\n" +
        "NarrowThresholdPx=210\r\n" +
        "PopupWidthPx=264\r\n" +
        "PopupHeightPx=32\r\n" +
        "[VHSV]\r\n" +
        "Enabled=1\r\n" +
        "[MixPalette]\r\n" +
        "Enabled=1\r\n")).ToArray();

    public static readonly string[] BaseRequiredComponentNames = {
        "CSPPlusCore.dll",
        "SmoothFilter_NativePasses.dll",
        "PlugIn/PAINT/CSP_BrushLab.dll",
        "PlugIn/PAINT/AA_CSPPlusLoader.dll"
    };

    // Legacy upstream DLLs actively retired and cleaned on upgrade/install/uninstall.
    public static readonly string[] LegacyUpstreamFileNames = {
        "CSPMOD.dll",
        "CSPMODVP.dll",
        "PlugIn/PAINT/AAload.dll",
        "PlugIn/PAINT/SmoothFilter_ReplaceColor.dll"
    };

    // Populated by LoadPayload(): BaseRequiredComponentNames + all embedded PlugIn/PAINT/SmoothFilter_*.dll
    public static string[] CoreComponentNames = BaseRequiredComponentNames;

    // Populated by LoadPayload(): CoreComponentNames + profiles/index.json + all profiles/<sha256>.json
    public static string[] Names = BaseRequiredComponentNames;

    public const string LegacyVhsvDll = "PlugIn/PAINT/CSP_VHSV_Diagnostic.dll";
    public const string LegacyVhsvConfig = "PlugIn/PAINT/CSP_VHSV_Diagnostic.output-path.txt";
    public const string LegacyVhsvHash = "ff39256ac02776c926a54dcba3658812654111530cd705bc30fdf5eb28c18522";

    static bool RetiredVhsvName(string name) {
        return name == LegacyVhsvDll || name == LegacyVhsvConfig;
    }

    public static bool IsSmoothFilterDllPath(string name) {
        if (String.IsNullOrEmpty(name)) return false;
        const string prefix = "PlugIn/PAINT/SmoothFilter_";
        const string suffix = ".dll";
        if (!name.StartsWith(prefix, StringComparison.Ordinal) || !name.EndsWith(suffix, StringComparison.Ordinal)) return false;
        string stem = name.Substring(prefix.Length, name.Length - prefix.Length - suffix.Length);
        return stem.Length >= 1 && stem.Length <= 64 && stem.All(c => (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_');
    }

    static bool IsLegacyUpstreamName(string name) {
        return LegacyUpstreamFileNames.Contains(name);
    }

    static bool CanBeCleanedOnInstall(string name) {
        return RetiredVhsvName(name) || IsLegacyUpstreamName(name) || name == LegacyAddressTableName || IsProfileJsonPath(name);
    }

    public static bool IsProfileJsonPath(string name) {
        if (String.IsNullOrEmpty(name)) return false;
        if (name == ProfilesIndexPath) return true;
        if (!name.StartsWith("profiles/", StringComparison.Ordinal) || !name.EndsWith(".json", StringComparison.Ordinal)) return false;
        string middle = name.Substring("profiles/".Length, name.Length - "profiles/".Length - ".json".Length);
        return ValidHash(middle);
    }

    public static bool IsAllowedManagedName(string name) {
        return BaseRequiredComponentNames.Contains(name) ||
               IsLegacyUpstreamName(name) ||
               IsSmoothFilterDllPath(name) ||
               IsProfileJsonPath(name) ||
               name == SettingsName ||
               name == LegacyAddressTableName ||
               RetiredVhsvName(name);
    }

    static bool ValidRetirements(List<SavedFile> files) {
        var retired = files.Where(f => RetiredVhsvName(f.Name)).ToArray();
        if (retired.Length == 0) return true;
        var dll = retired.SingleOrDefault(f => f.Name == LegacyVhsvDll);
        return dll != null &&
               ((dll.Before == LegacyVhsvHash && dll.After == null) || (dll.Before == null && dll.After == LegacyVhsvHash)) &&
               retired.All(f => !f.PreserveOnUninstall && ((f.Before != null && f.After == null) || (f.Before == null && f.After != null)));
    }

    public static JavaScriptSerializer Json = new JavaScriptSerializer { MaxJsonLength = 8 * 1024 * 1024 };

    public static string Hash(byte[] bytes) {
        using (var h = SHA256.Create()) return Hex(h.ComputeHash(bytes));
    }

    static string Hex(byte[] bytes) {
        return BitConverter.ToString(bytes).Replace("-", "").ToLowerInvariant();
    }

    public static string HashFile(string path) {
        using (var s = File.OpenRead(path))
        using (var h = SHA256.Create()) return Hex(h.ComputeHash(s));
    }

    public static string ExistingHash(string path) {
        return File.Exists(path) ? HashFile(path) : null;
    }

    public static bool ValidHash(string hash) {
        return hash != null && hash.Length == 64 && hash.All(c => "0123456789abcdef".IndexOf(c) >= 0);
    }

    static bool ValidId(string id) {
        return id != null && id.Length == 32 && id.All(c => "0123456789abcdef".IndexOf(c) >= 0);
    }

    public static bool IsAdministrator() {
        try {
            using (var id = WindowsIdentity.GetCurrent()) {
                return new WindowsPrincipal(id).IsInRole(WindowsBuiltInRole.Administrator);
            }
        } catch {
            return false;
        }
    }

    public static bool CanWriteDirectory(string root) {
        try {
            root = Path.GetFullPath(root);
            if (!Directory.Exists(root)) return false;
            string probe = Safe(root, ".cspplus-perm-probe-" + Guid.NewGuid().ToString("N") + ".tmp");
            using (new FileStream(probe, FileMode.CreateNew, FileAccess.Write, FileShare.None, 16, FileOptions.DeleteOnClose)) {
                return true;
            }
        } catch (UnauthorizedAccessException) {
            return false;
        } catch {
            return true;
        }
    }

    sealed class TransactionLock : IDisposable {
        Mutex mutex;
        bool held;
        public TransactionLock(string root) {
            string key = Hash(Encoding.UTF8.GetBytes(Path.GetFullPath(root).TrimEnd('\\', '/').ToUpperInvariant()));
            mutex = new Mutex(false, "Global\\CSPPlus-Transaction-" + key);
            try {
                try { held = mutex.WaitOne(1000); } catch (AbandonedMutexException) { held = true; }
                if (!held) throw new TimeoutException("另一个安装、卸载或验证操作正在使用此目录，请稍后重试。");
            } catch {
                mutex.Dispose();
                throw;
            }
        }
        public void Dispose() {
            if (held) { held = false; mutex.ReleaseMutex(); }
            mutex.Dispose();
        }
    }

    public static IDisposable LockTarget(string root) {
        Safe(root, ReceiptName);
        return new TransactionLock(root);
    }

    public static string InstallationIdentity(InstallReceipt receipt) {
        if (!String.IsNullOrEmpty(receipt.InstallationId)) return receipt.InstallationId;
        return "legacy:" + Hash(Encoding.UTF8.GetBytes(Json.Serialize(new {
            receipt.Target, receipt.Backup, receipt.HostHash, receipt.InstalledUtc,
            ExecutableName = ExecutableName(receipt)
        })));
    }

    public static string Safe(string root, string name) {
        if (String.IsNullOrEmpty(name) || Path.IsPathRooted(name)) throw new Exception("Invalid relative path.");
        string prefix = Path.GetFullPath(root).TrimEnd('\\', '/') + Path.DirectorySeparatorChar;
        string path = Path.GetFullPath(Path.Combine(prefix, name.Replace('/', Path.DirectorySeparatorChar)));
        if (!path.StartsWith(prefix, StringComparison.OrdinalIgnoreCase)) throw new Exception("Path outside root.");
        for (string p = path; p != null; p = Path.GetDirectoryName(p))
            if ((File.Exists(p) || Directory.Exists(p)) && (File.GetAttributes(p) & FileAttributes.ReparsePoint) != 0)
                throw new Exception("不支持符号链接或目录联接：" + p);
        return path;
    }

    public static void WriteJson(string path, object value) {
        File.WriteAllText(path, Json.Serialize(value), new UTF8Encoding(false));
    }

    public static PayloadManifest Manifest;
    public static Dictionary<string, byte[]> Data;

    public static void LoadPayload() {
        byte[] bytes;
        using (var s = Assembly.GetExecutingAssembly().GetManifestResourceStream("payload.zip"))
        using (var m = new MemoryStream()) {
            if (s == null) throw new Exception("Payload missing.");
            s.CopyTo(m);
            bytes = m.ToArray();
        }
        if (Hash(bytes) != PackageIdentity.PayloadHash) throw new Exception("安装器内嵌文件校验失败。");
        Data = new Dictionary<string, byte[]>();
        using (var m = new MemoryStream(bytes))
        using (var z = new ZipArchive(m, ZipArchiveMode.Read)) {
            foreach (var e in z.Entries) {
                if (e.Length > 32 * 1024 * 1024) throw new Exception("Payload entry too large.");
                using (var s = e.Open())
                using (var b = new MemoryStream()) {
                    s.CopyTo(b);
                    Data.Add(e.FullName, b.ToArray());
                }
            }
        }
        Manifest = Json.Deserialize<PayloadManifest>(Encoding.UTF8.GetString(Data["manifest.json"]));
        if (Manifest == null || Manifest.SchemaVersion != 2 || Manifest.PluginAbiVersion != 2 ||
            Manifest.Files == null || Manifest.Files.Count < BaseRequiredComponentNames.Length || Manifest.Files.Count > 64 ||
            BaseRequiredComponentNames.Any(req => !Manifest.Files.ContainsKey(req)) ||
            Manifest.Files.Keys.Any(k => !BaseRequiredComponentNames.Contains(k) && !IsSmoothFilterDllPath(k)) ||
            Manifest.ProfilesIndex != ProfilesIndexPath || !ValidHash(Manifest.ProfilesIndexHash) ||
            Manifest.Profiles == null || Manifest.Profiles.Count == 0)
            throw new Exception("Invalid payload manifest.");
        var coreList = new List<string>(BaseRequiredComponentNames);
        foreach (string k in Manifest.Files.Keys.Where(k => !BaseRequiredComponentNames.Contains(k)).OrderBy(s => s, StringComparer.Ordinal))
            coreList.Add(k);
        CoreComponentNames = coreList.ToArray();
        ExpandPayloadAliases();
        foreach (var name in CoreComponentNames)
            if (!Data.ContainsKey(name) || Hash(Data[name]) != Manifest.Files[name])
                throw new Exception("组件校验失败：" + name);
        if (!Data.ContainsKey(ProfilesIndexPath) || Data[ProfilesIndexPath].Length > 256 * 1024 ||
            Hash(Data[ProfilesIndexPath]) != Manifest.ProfilesIndexHash)
            throw new Exception("内嵌版本索引校验失败。");
        ValidateProfiles();
        var managed = new List<string>(CoreComponentNames);
        managed.Add(ProfilesIndexPath);
        foreach (var pf in Manifest.Profiles.Values.Select(p => p.ProfileFile).OrderBy(s => s, StringComparer.Ordinal))
            managed.Add(pf);
        Names = managed.ToArray();
    }

    public static void ExpandPayloadAliases() {
        if (Manifest.Aliases == null || Manifest.Aliases.Count == 0) return;
        var expected = new Dictionary<string, string>(Manifest.Files);
        expected[ProfilesIndexPath] = Manifest.ProfilesIndexHash;
        if (Manifest.Profiles != null) foreach (var pair in Manifest.Profiles) {
            var p = pair.Value;
            if (!ValidHash(pair.Key) || p == null || p.ProfileFile != "profiles/" + pair.Key + ".json" || !ValidHash(p.ProfileHash))
                throw new Exception("Invalid alias profile.");
            expected.Add(p.ProfileFile, p.ProfileHash);
        }
        if (Manifest.Aliases.Count > 32) throw new Exception("Too many payload aliases.");
        foreach (var pair in Manifest.Aliases) {
            string target = pair.Value;
            if (!expected.ContainsKey(pair.Key) || String.IsNullOrEmpty(target) || !expected.ContainsKey(target) ||
                Data.ContainsKey(pair.Key) || !Data.ContainsKey(target) || Manifest.Aliases.ContainsKey(target) ||
                expected[pair.Key] != expected[target] || Hash(Data[target]) != expected[pair.Key])
                throw new Exception("Invalid payload alias: " + pair.Key);
        }
        foreach (var pair in Manifest.Aliases) Data.Add(pair.Key, Data[pair.Value]);
    }

    static void ValidateProfiles() {
        if (Manifest.Profiles == null || Manifest.Profiles.Count == 0) throw new Exception("Missing host profiles.");
        if (Manifest.Profiles.Count > 64) throw new Exception("Too many embedded host profiles.");
        foreach (var pair in Manifest.Profiles) {
            var p = pair.Value;
            if (!ValidHash(pair.Key) || p == null || String.IsNullOrWhiteSpace(p.DisplayName) || p.DisplayName.Length > 96 ||
                String.IsNullOrWhiteSpace(p.Version) || p.Version.Length > 64 ||
                p.ProfileFile != "profiles/" + pair.Key + ".json" || !ValidHash(p.ProfileHash) ||
                !Data.ContainsKey(p.ProfileFile) || Data[p.ProfileFile].Length > 512 * 1024 ||
                Hash(Data[p.ProfileFile]) != p.ProfileHash)
                throw new Exception("内嵌版本配置校验失败：" + pair.Key);
        }
    }

    public static PayloadProfile Profile(string hash) {
        PayloadProfile p;
        if (hash != null && Manifest != null && Manifest.Profiles != null &&
            Manifest.Profiles.TryGetValue(hash.ToLowerInvariant(), out p))
            return p;
        return null;
    }

    public static bool KnownHost(string hash) {
        return Profile(hash) != null;
    }

    public static Dictionary<string, byte[]> PayloadFor(string hostHash) {
        ValidateProfiles();
        var result = new Dictionary<string, byte[]>();
        foreach (string name in CoreComponentNames) {
            if (!Data.ContainsKey(name) || Hash(Data[name]) != Manifest.Files[name])
                throw new Exception("组件校验失败：" + name);
            result.Add(name, Data[name]);
        }
        if (!Data.ContainsKey(ProfilesIndexPath) || Hash(Data[ProfilesIndexPath]) != Manifest.ProfilesIndexHash)
            throw new Exception("版本索引校验失败：" + ProfilesIndexPath);
        result.Add(ProfilesIndexPath, Data[ProfilesIndexPath]);
        foreach (var pair in Manifest.Profiles.OrderBy(kv => kv.Key, StringComparer.Ordinal)) {
            var p = pair.Value;
            if (!Data.ContainsKey(p.ProfileFile) || Hash(Data[p.ProfileFile]) != p.ProfileHash)
                throw new Exception("版本配置校验失败：" + p.ProfileFile);
            result.Add(p.ProfileFile, Data[p.ProfileFile]);
        }
        return result;
    }

    public static Dictionary<string, string> ExpectedFiles(string hostHash) {
        return PayloadFor(hostHash).ToDictionary(p => p.Key, p => Hash(p.Value));
    }

    public static void Closed(string exe) {
        var busy = TargetProcesses.Observe(exe).Where(p => p.BlocksTarget).ToList();
        if (busy.Count != 0)
            throw new Exception("请保存作品并退出所选程序及同目录的绘画程序后安装或卸载。不会强制终止进程。\r\n进程：" +
                String.Join(", ", busy.Select(p => p.Pid.ToString())));
    }

    public static string NormalizeExecutable(string exe) {
        if (String.IsNullOrWhiteSpace(exe)) throw new Exception("请选择或输入主程序 EXE 路径。");
        exe = exe.Trim();
        if (exe.Length >= 2 && exe[0] == '"' && exe[exe.Length - 1] == '"') exe = exe.Substring(1, exe.Length - 2);
        if (!String.Equals(Path.GetExtension(exe), ".exe", StringComparison.OrdinalIgnoreCase))
            throw new Exception("请选择 EXE 文件，文件名不限。");
        return Path.GetFullPath(exe);
    }

    public static string ExecutableName(InstallReceipt receipt) {
        string name = String.IsNullOrEmpty(receipt.ExecutableName) ? "CLIPStudioPaint.exe" : receipt.ExecutableName;
        if (name != Path.GetFileName(name) || name.IndexOfAny(new[] { '/', '\\', ':' }) >= 0 ||
            !String.Equals(Path.GetExtension(name), ".exe", StringComparison.OrdinalIgnoreCase))
            throw new Exception("安装记录中的主程序名无效。");
        return name;
    }

    public static string ReceiptExecutable(string root, InstallReceipt receipt) {
        return Safe(root, ExecutableName(receipt));
    }

    public static void MatchReceiptTarget(string exe, InstallReceipt receipt) {
        if (!String.Equals(NormalizeExecutable(exe), ReceiptExecutable(receipt.Target, receipt), StringComparison.OrdinalIgnoreCase))
            throw new Exception("此目录已有另一个主程序的安装记录，请选择：" + ReceiptExecutable(receipt.Target, receipt));
    }

    public static string Root(string exe) {
        exe = NormalizeExecutable(exe);
        string root = Path.GetDirectoryName(exe);
        Safe(root, Path.GetFileName(exe));
        return root;
    }

    public static void Supported(string exe) {
        exe = NormalizeExecutable(exe);
        Root(exe);
        if (Diagnostics.Machine(exe) != 0x8664) throw new Exception("当前组件需要 Windows x64 主程序。");
        Diagnostics.Pe(exe);
    }

    public static void Dependencies(string root) {
        foreach (string name in new[] { "msvcp140.dll", "vcruntime140.dll", "vcruntime140_1.dll" }) {
            string local = Safe(root, name), system = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.System), name);
            string candidate = File.Exists(local) ? local : system;
            if (!File.Exists(candidate) || Diagnostics.Machine(candidate) != 0x8664)
                throw new Exception("缺少 x64 Visual C++ 运行库：" + name + "。请安装微软 x64 运行库后重试。");
        }
    }

    class Plan {
        public string Name, Before, After, Source, Stage;
        public bool PreserveOnUninstall;
    }

#if TEST
    public static Action<int> BeforeSwap;
    public static Action<string> TransactionCheckpoint;
#endif

    static void Put(string source, string destination) {
        if (File.Exists(destination)) File.Replace(source, destination, null);
        else File.Move(source, destination);
    }

    static void DurableBytes(string path, byte[] bytes) {
        using (var s = new FileStream(path, FileMode.CreateNew, FileAccess.Write, FileShare.None, 4096, FileOptions.WriteThrough)) {
            s.Write(bytes, 0, bytes.Length);
            s.Flush(true);
        }
    }

    static void DurableCopy(string source, string destination) {
        using (var input = File.OpenRead(source))
        using (var output = new FileStream(destination, FileMode.CreateNew, FileAccess.Write, FileShare.None, 65536, FileOptions.WriteThrough)) {
            input.CopyTo(output);
            output.Flush(true);
        }
    }

    static byte[] BoundedBytes(string path) {
        using (var s = File.OpenRead(path)) {
            if (s.Length > 256 * 1024) throw new IOException("安装事务记录过大。");
            using (var r = new BinaryReader(s)) return r.ReadBytes((int)s.Length);
        }
    }

    static bool BackupPath(string relative) {
        if (relative == null || !relative.StartsWith("CSPPlus-backups/", StringComparison.Ordinal)) return false;
        string leaf = relative.Substring("CSPPlus-backups/".Length);
        return leaf.Length > 0 && leaf != "." && leaf != ".." && leaf.IndexOfAny(new[] { '/', '\\', ':' }) < 0;
    }

    static PendingTransaction ReadPending(string root, out string hash) {
        byte[] bytes = BoundedBytes(Safe(root, PendingName));
        hash = Hash(bytes);
        var p = Json.Deserialize<PendingTransaction>(Encoding.UTF8.GetString(bytes));
        if (p == null || p.Schema != 1 || !ValidId(p.Id) ||
            !String.Equals(Path.GetFullPath(p.Target), Path.GetFullPath(root), StringComparison.OrdinalIgnoreCase) ||
            !BackupPath(p.Backup) || (p.HostHash != null && !ValidHash(p.HostHash)) ||
            (p.BeforeReceiptHash != null && !ValidHash(p.BeforeReceiptHash)) ||
            (p.AfterReceiptHash != null && !ValidHash(p.AfterReceiptHash)) ||
            p.Files == null || p.Files.Count < 1 || p.Files.Count > 160 ||
            p.Files.Any(f => f == null) || p.Files.Select(f => f.Name).Distinct().Count() != p.Files.Count ||
            p.Files.Any(f => !IsAllowedManagedName(f.Name) ||
                (f.Before != null && !ValidHash(f.Before)) ||
                (f.After != null && !ValidHash(f.After)) ||
                (f.Before == null && f.After == null)) ||
            !ValidRetirements(p.Files))
            throw new IOException("未完成事务记录无效，保留现场及备份，停止自动恢复。");
        ExecutableName(new InstallReceipt { ExecutableName = p.ExecutableName });
        var saved = Json.Deserialize<InstallReceipt>(Encoding.UTF8.GetString(BoundedBytes(Safe(Safe(root, p.Backup), "receipt.json"))));
        if (saved == null || saved.InstallationId != p.Id || saved.Target != p.Target || saved.Backup != p.Backup ||
            saved.ExecutableName != p.ExecutableName || saved.OriginalExecutableHash != p.HostHash ||
            Json.Serialize(saved.Files) != Json.Serialize(p.Files))
            throw new IOException("待恢复事务与原始备份计划不一致，保留现场并停止恢复。");
        return p;
    }

    static void CheckPendingIdentity(string root, string expected) {
        if (ExistingHash(Safe(root, PendingName)) != expected)
            throw new IOException("未完成事务记录发生变化，停止恢复。");
    }

    static void ForgetPending(string root, string expected, Report report) {
        CheckPendingIdentity(root, expected);
        File.Delete(Safe(root, PendingName));
        report.Event("pending_transaction_cleared", expected);
    }

    static string RecoverPendingLocked(string root, Report report, Action ensureClosed, string executableName, bool forceRollback = false) {
        if (!File.Exists(Safe(root, PendingName))) return "none";
        string journalHash;
        var p = ReadPending(root, out journalHash);
        if (!String.Equals(p.ExecutableName, executableName, StringComparison.OrdinalIgnoreCase))
            throw new IOException("未完成事务属于另一个主程序，请先选择：" + p.ExecutableName);
        ensureClosed();
        string host = Safe(root, p.ExecutableName), backup = Safe(root, p.Backup), marker = Safe(root, ReceiptName);
        if (ExistingHash(host) != p.HostHash) throw new IOException("未完成事务的主程序已改变，保留备份并停止自动恢复。");
        if (p.HostHash != null && ExistingHash(Safe(backup, p.ExecutableName)) != p.HostHash)
            throw new IOException("未完成事务的主程序备份损坏，停止自动恢复。");
        string beforeMarker = Safe(backup, "previous-install-receipt.json"), afterMarker = Safe(backup, "next-install-receipt.json");
        if ((p.BeforeReceiptHash != null && ExistingHash(beforeMarker) != p.BeforeReceiptHash) ||
            (p.AfterReceiptHash != null && ExistingHash(afterMarker) != p.AfterReceiptHash))
            throw new IOException("未完成事务的安装记录备份损坏。");
        string markerHash = ExistingHash(marker);
        if (markerHash != p.BeforeReceiptHash && markerHash != p.AfterReceiptHash)
            throw new IOException("安装记录被其他操作修改，停止自动恢复。");
        foreach (var f in p.Files) {
            string current = ExistingHash(Safe(root, f.Name));
            if (current != f.Before && current != f.After)
                throw new IOException("未完成事务的目标文件被修改，保留现场：" + f.Name);
            if (f.Before != null && ExistingHash(Safe(backup, f.Name)) != f.Before)
                throw new IOException("未完成事务的组件备份损坏：" + f.Name);
        }
        if (!forceRollback && markerHash == p.AfterReceiptHash && p.Files.All(f => ExistingHash(Safe(root, f.Name)) == f.After)) {
            ForgetPending(root, journalHash, report);
            report.Event("pending_transaction_already_committed", p.Id);
            return "committed";
        }
        report.Event("pending_transaction_recovery", p);
        foreach (var f in p.Files.AsEnumerable().Reverse()) {
            ensureClosed();
            CheckPendingIdentity(root, journalHash);
            if (ExistingHash(host) != p.HostHash || ExistingHash(marker) != markerHash)
                throw new IOException("恢复期间主程序或安装记录变化，保留剩余恢复状态。");
            string destination = Safe(root, f.Name), current = ExistingHash(destination);
            if (current == f.Before) continue;
            if (current != f.After) throw new IOException("恢复期间文件发生变化：" + f.Name);
            if (f.Before == null) {
                File.Delete(destination);
            } else {
                string source = Safe(backup, f.Name);
                if (HashFile(source) != f.Before) throw new IOException("恢复期间备份变化：" + f.Name);
                Directory.CreateDirectory(Path.GetDirectoryName(destination));
                string temp = Safe(root, f.Name + "." + p.Id + ".restore");
                if (File.Exists(temp)) {
                    if (HashFile(temp) != f.Before) throw new IOException("恢复临时文件已更改：" + f.Name);
                } else {
                    DurableCopy(source, temp);
                }
                if (HashFile(temp) != f.Before || ExistingHash(destination) != f.After)
                    throw new IOException("恢复前校验失败：" + f.Name);
                Put(temp, destination);
            }
            if (ExistingHash(destination) != f.Before) throw new IOException("恢复后校验失败：" + f.Name);
            report.Event("restored", f.Name);
#if TEST
            if (TransactionCheckpoint != null) TransactionCheckpoint("recovery_file_restored");
#endif
        }
        ensureClosed();
        CheckPendingIdentity(root, journalHash);
        if (ExistingHash(marker) != markerHash) throw new IOException("恢复安装记录前检测到并发更改。");
        if (markerHash != p.BeforeReceiptHash) {
            if (p.BeforeReceiptHash == null) {
                File.Delete(marker);
            } else {
                byte[] bytes = BoundedBytes(beforeMarker);
                if (Hash(bytes) != p.BeforeReceiptHash) throw new IOException("原安装记录备份变化。");
                string temp = marker + "." + Guid.NewGuid().ToString("N") + ".restore";
                DurableBytes(temp, bytes);
                Put(temp, marker);
            }
        }
        if (ExistingHash(marker) != p.BeforeReceiptHash || p.Files.Any(f => ExistingHash(Safe(root, f.Name)) != f.Before))
            throw new IOException("恢复最终校验失败。");
        ForgetPending(root, journalHash, report);
        report.Event("pending_transaction_restored", p.Id);
        return "restored";
    }

    public static string RecoverPending(string root, Report report, Action ensureClosed, string executableName) {
        using (LockTarget(root))
            return RecoverPendingLocked(root, report, ensureClosed, ExecutableName(new InstallReceipt { ExecutableName = executableName }));
    }

    static void Apply(string root, List<Plan> plan, Report report, Action ensureClosed, string receiptText, string executableName,
                      string expectedHostHash = null, bool checkExpectedHost = false, string expectedReceiptHash = null, bool checkExpectedReceipt = false) {
        ensureClosed();
        string host = Safe(root, executableName);
        string originalHost = ExistingHash(host);
        if (checkExpectedHost && originalHost != expectedHostHash)
            throw new Exception("选择版本配置后主程序发生变化，请重新检测后安装。");
        string marker = Safe(root, ReceiptName), markerBefore = ExistingHash(marker);
        if (checkExpectedReceipt && markerBefore != expectedReceiptHash)
            throw new IOException("安装记录发生变化，停止操作。");
        if (File.Exists(Safe(root, PendingName)))
            throw new IOException("仍有未完成安装事务，必须先恢复。");
        byte[] oldMarker = markerBefore == null ? null : BoundedBytes(marker);
        if (oldMarker != null && Hash(oldMarker) != markerBefore)
            throw new IOException("读取安装记录期间发生变化。");
        string id = Guid.NewGuid().ToString("N"), relative = "CSPPlus-backups/" + DateTime.UtcNow.ToString("yyyyMMddTHHmmssZ") + "-" + id;
        string backup = Safe(root, relative);
        Directory.CreateDirectory(backup);
        report.Fields["backup"] = backup;
        string defaultHostHash = Manifest != null && Manifest.Profiles != null && Manifest.Profiles.Count > 0
            ? Manifest.Profiles.Keys.OrderBy(k => k, StringComparer.Ordinal).First()
            : new string('0', 64);
        var receipt = new InstallReceipt {
            Target = root,
            Backup = relative,
            HostHash = originalHost ?? defaultHostHash,
            Files = new List<SavedFile>(),
            InstallationId = id,
            ExecutableName = executableName,
            OriginalExecutableHash = originalHost,
            InstalledUtc = DateTime.UtcNow.ToString("o"),
            TrialPending = originalHost != null && receiptText == ""
        };
        var stages = new List<Plan>();
        bool journalPublished = false, committed = false;
        string journalHash = null;
        try {
            if (originalHost != null) {
                string copy = Safe(backup, executableName);
                DurableCopy(host, copy);
                if (HashFile(copy) != originalHost) throw new Exception("主程序备份校验失败，未开始替换组件。");
                report.Event("executable_backup_verified", new { file = copy, sha256 = originalHost });
            }
            foreach (var p in plan) {
                string dest = Safe(root, p.Name);
                if (ExistingHash(dest) != p.Before) throw new Exception("准备期间文件发生变化：" + p.Name);
                if (p.Before != null) {
                    string save = Safe(backup, p.Name);
                    Directory.CreateDirectory(Path.GetDirectoryName(save));
                    DurableCopy(dest, save);
                    if (HashFile(save) != p.Before) throw new Exception("Backup hash mismatch.");
                }
                receipt.Files.Add(new SavedFile { Name = p.Name, Before = p.Before, After = p.After, PreserveOnUninstall = p.PreserveOnUninstall });
                if (p.After != null) {
                    Directory.CreateDirectory(Path.GetDirectoryName(dest));
                    p.Stage = dest + "." + Guid.NewGuid().ToString("N") + ".new";
                    stages.Add(p);
                    DurableCopy(p.Source, p.Stage);
                    if (HashFile(p.Stage) != p.After) throw new Exception("Staging hash mismatch.");
                }
            }
            if (oldMarker != null) DurableBytes(Safe(backup, "previous-install-receipt.json"), oldMarker);
            byte[] afterMarker = receiptText == null ? null : new UTF8Encoding(false).GetBytes(receiptText.Length == 0 ? Json.Serialize(receipt) : receiptText);
            if (afterMarker != null) DurableBytes(Safe(backup, "next-install-receipt.json"), afterMarker);
            DurableBytes(Safe(backup, "receipt.json"), new UTF8Encoding(false).GetBytes(Json.Serialize(receipt)));
            report.Event("backup_verified", receipt);
            var journal = new PendingTransaction {
                Schema = 1, Id = id, Target = root, Backup = relative, ExecutableName = executableName, HostHash = originalHost,
                BeforeReceiptHash = markerBefore, AfterReceiptHash = afterMarker == null ? null : Hash(afterMarker), Files = receipt.Files
            };
            byte[] journalBytes = new UTF8Encoding(false).GetBytes(Json.Serialize(journal));
            journalHash = Hash(journalBytes);
            string pending = Safe(root, PendingName), journalTemp = pending + "." + id + ".new";
            try {
                DurableBytes(journalTemp, journalBytes);
                File.Move(journalTemp, pending);
                journalPublished = true;
            } finally {
                if (File.Exists(journalTemp) && HashFile(journalTemp) == journalHash) File.Delete(journalTemp);
            }
            report.Event("pending_transaction_published", new { id = id, sha256 = journalHash });
#if TEST
            if (TransactionCheckpoint != null) TransactionCheckpoint("journal_published");
#endif
            int index = 0;
            foreach (var p in plan) {
                ensureClosed();
                CheckPendingIdentity(root, journalHash);
                string dest = Safe(root, p.Name);
                if (ExistingHash(host) != originalHost || ExistingHash(marker) != markerBefore)
                    throw new Exception("试装期间主程序或安装记录发生变化，停止替换。");
                if (ExistingHash(dest) != p.Before) throw new Exception("替换前文件发生变化：" + p.Name);
#if TEST
                if (BeforeSwap != null) BeforeSwap(index);
#endif
                index++;
                if (p.After == null) {
                    if (File.Exists(dest)) File.Delete(dest);
                } else {
                    Put(p.Stage, dest);
                }
                if (ExistingHash(dest) != p.After) throw new Exception("安装后校验失败：" + p.Name);
                report.Event("file_applied", new { name = p.Name, sha256 = p.After });
            }
            ensureClosed();
            CheckPendingIdentity(root, journalHash);
            if (ExistingHash(host) != originalHost || ExistingHash(marker) != markerBefore)
                throw new Exception("提交前主程序或安装记录发生变化。");
#if TEST
            if (TransactionCheckpoint != null) TransactionCheckpoint("before_receipt_commit");
#endif
            if (afterMarker == null) {
                if (File.Exists(marker)) File.Delete(marker);
            } else {
                string temp = marker + "." + id + ".new";
                DurableBytes(temp, afterMarker);
                Put(temp, marker);
            }
            committed = true;
#if TEST
            if (TransactionCheckpoint != null) TransactionCheckpoint("receipt_committed");
#endif
            try { ForgetPending(root, journalHash, report); } catch (Exception e) { report.Event("pending_cleanup_deferred", e.Message); }
            report.Event("transaction_complete", new { backup = backup, installationId = id });
        } catch (Exception failure) {
            report.Event("transaction_failed", failure.ToString());
            var errors = new List<string>();
            if (journalPublished && !committed) try {
                CheckPendingIdentity(root, journalHash);
                RecoverPendingLocked(root, report, ensureClosed, executableName, true);
            } catch (Exception e) { errors.Add(e.Message); }
            report.Fields["rollbackErrors"] = errors;
            report.Event("executable_rollback_check", new { unchanged = ExistingHash(host) == originalHost, backup = originalHost != null ? Safe(backup, executableName) : null });
            report.Event("rollback_result", new { complete = errors.Count == 0, errors = errors });
            throw new Exception((errors.Count == 0 ? "操作失败，本次已替换文件已恢复。" : "操作失败，恢复未完成；请保留备份和 CSPPlus-pending.json 后重试恢复。") +
                "\r\n" + failure.Message + "\r\n备份：" + backup, failure);
        } finally {
            foreach (var p in stages) try {
                if (File.Exists(p.Stage) && HashFile(p.Stage) == p.After) File.Delete(p.Stage);
            } catch (Exception e) { report.Event("stage_cleanup_failed", e.Message); }
        }
    }

    public static string Install(string exe, Report report) {
        exe = NormalizeExecutable(exe);
        Supported(exe);
        Closed(exe);
        string root = Root(exe);
        Dependencies(root);
        using (LockTarget(root)) {
            Action closed = () => Closed(exe);
            string message = InstallFiles(root, report, closed, Path.GetFileName(exe));
            var receipt = ReadReceipt(root);
            string identity = InstallationIdentity(receipt);
            if (receipt.TrialPending) try {
                TrialMonitor.Start(root, report.DirectoryPath, identity);
            } catch (Exception e) {
                report.Event("monitor_start_failed", e.Message);
                UninstallFiles(root, report, closed, false, identity);
                throw new Exception("无法启动试装验证程序，已恢复组件。", e);
            }
            return message;
        }
    }

    static string CleanupModifiedPreviousLocked(string root, Report report, Action ensureClosed, string executableName, InstallReceipt oldReceipt) {
        var cleanPlan = new List<Plan>();
        var candidateNames = new HashSet<string>(StringComparer.Ordinal);
        if (oldReceipt != null && oldReceipt.Files != null) {
            foreach (var f in oldReceipt.Files) {
                if (f != null && !f.PreserveOnUninstall && f.Name != SettingsName && IsAllowedManagedName(f.Name))
                    candidateNames.Add(f.Name);
            }
        }
        candidateNames.Add(LegacyAddressTableName);
        foreach (string legacy in LegacyUpstreamFileNames)
            candidateNames.Add(legacy);
        foreach (string name in candidateNames.OrderBy(s => s, StringComparer.Ordinal)) {
            string existing = ExistingHash(Safe(root, name));
            if (existing != null) cleanPlan.Add(new Plan { Name = name, Before = existing, After = null });
        }
        string marker = Safe(root, ReceiptName);
        string markerHash = ExistingHash(marker);
        if (cleanPlan.Count > 0) {
            Apply(root, cleanPlan, report, ensureClosed, null, executableName, null, false, markerHash, true);
        } else if (File.Exists(marker)) {
            string id = Guid.NewGuid().ToString("N");
            string backup = Safe(root, "CSPPlus-backups/" + DateTime.UtcNow.ToString("yyyyMMddTHHmmssZ") + "-" + id);
            Directory.CreateDirectory(backup);
            DurableCopy(marker, Safe(backup, "previous-install-receipt.json"));
            File.Delete(marker);
            report.Event("stale_receipt_archived_and_removed", new { backup = backup, sha256 = markerHash });
        }
        return "auto_cleaned_modified";
    }

    public static string InstallFiles(string root, Report report, Action ensureClosed, string executableName = "CLIPStudioPaint.exe") {
        root = Path.GetFullPath(root);
        var plan = new List<Plan>();
        using (LockTarget(root)) {
            executableName = ExecutableName(new InstallReceipt { ExecutableName = executableName });
            string hostHash = ExistingHash(Safe(root, executableName));
            var selected = PayloadFor(hostHash);
            var expected = selected.ToDictionary(p => p.Key, p => Hash(p.Value));
            RecoverPendingLocked(root, report, ensureClosed, executableName);
            var profile = Profile(hostHash);
            report.Event("host_profile_selected", new {
                hostSha256 = hostHash,
                known = KnownHost(hostHash),
                displayName = profile != null ? profile.DisplayName : null,
                family = profile != null ? profile.Family : null,
                version = profile != null ? profile.Version : null,
                isPacked = profile != null && profile.IsPacked,
                profileRevision = profile != null ? profile.ProfileRevision : 0,
                experimental = profile != null && profile.Experimental,
                profilesIndexSha256 = expected[ProfilesIndexPath]
            });

            // Automatically uninstall any prior plugin installation before deploying the new release.
            string previousPrefix = null;
            string marker = Safe(root, ReceiptName);
            if (File.Exists(marker)) {
                InstallReceipt oldReceipt = null;
                bool receiptValid = false;
                try {
                    oldReceipt = ReadReceipt(root);
                    MatchReceiptTarget(Safe(root, executableName), oldReceipt);
                    receiptValid = true;
                } catch (Exception e) {
                    if (e.Message != null && e.Message.Contains("此目录已有另一个主程序的安装记录")) throw;
                    report.Event("previous_receipt_invalid_for_clean_uninstall", e.Message);
                }

                if (receiptValid) {
                    try {
                        UninstallFiles(root, report, ensureClosed, true, InstallationIdentity(oldReceipt));
                        report.Event("auto_uninstall_previous_complete", new {
                            previousId = oldReceipt.InstallationId,
                            previousHostHash = oldReceipt.HostHash,
                            currentHostHash = hostHash
                        });
                        previousPrefix = "已自动卸载之前的插件并保留个人设置与备份。";
                    } catch (Exception uninstallErr) {
                        report.Event("auto_uninstall_strict_fallback", uninstallErr.Message);
                        CleanupModifiedPreviousLocked(root, report, ensureClosed, executableName, oldReceipt);
                        report.Event("auto_uninstall_previous_cleaned_modified", new { previousId = oldReceipt.InstallationId });
                        previousPrefix = "检测到旧插件文件曾被修改，已先备份并自动清理旧插件（个人设置已保留）。";
                    }
                } else {
                    CleanupModifiedPreviousLocked(root, report, ensureClosed, executableName, null);
                    previousPrefix = "检测到损坏的旧版安装记录，已备份归档并清理旧配置。";
                }
            }

            string payload = Path.Combine(report.DirectoryPath, "payload");
            Directory.CreateDirectory(payload);
            foreach (string name in Names) {
                string source = Safe(payload, name);
                Directory.CreateDirectory(Path.GetDirectoryName(source));
                File.WriteAllBytes(source, selected[name]);
                if (HashFile(source) != expected[name]) throw new Exception("Payload changed.");
                plan.Add(new Plan { Name = name, Before = ExistingHash(Safe(root, name)), After = expected[name], Source = source });
            }
            if (!File.Exists(Safe(root, SettingsName))) {
                string source = Safe(payload, SettingsName);
                File.WriteAllBytes(source, DefaultSettings);
                plan.Add(new Plan { Name = SettingsName, Before = null, After = Hash(DefaultSettings), Source = source, PreserveOnUninstall = true });
            }
            // Also retire legacy v1 CSPAddrTable.json if left over from an unreceipted/manual install
            string legacyAddrHash = ExistingHash(Safe(root, LegacyAddressTableName));
            if (legacyAddrHash != null) {
                plan.Add(new Plan { Name = LegacyAddressTableName, Before = legacyAddrHash, After = null });
                report.Event("legacy_addr_table_cleanup_planned", new { sha256 = legacyAddrHash });
            }
            // Actively retire any leftover legacy upstream DLLs (CSPMOD.dll / CSPMODVP.dll / AAload.dll / ReplaceColor)
            foreach (string legacyName in LegacyUpstreamFileNames) {
                string legacyHash = ExistingHash(Safe(root, legacyName));
                if (legacyHash != null) {
                    plan.Add(new Plan { Name = legacyName, Before = legacyHash, After = null });
                    report.Event("legacy_upstream_cleanup_planned", new { name = legacyName, sha256 = legacyHash });
                }
            }
            try {
                if (KnownHost(hostHash)) {
                    string legacy = ExistingHash(Safe(root, LegacyVhsvDll));
                    if (legacy != null) {
                        if (legacy != LegacyVhsvHash)
                            throw new Exception("独立 V-HSV 组件不是已核验的 0.1.25，未修改安装目录。请保留该组件并先核对其版本。");
                        plan.Add(new Plan { Name = LegacyVhsvDll, Before = legacy, After = null });
                        string sidecar = ExistingHash(Safe(root, LegacyVhsvConfig));
                        if (sidecar != null) plan.Add(new Plan { Name = LegacyVhsvConfig, Before = sidecar, After = null });
                        report.Event("vhsv_standalone_migration_planned", new { version = "0.1.25", sha256 = legacy, restoreOnUninstall = true });
                    }
                }
                Apply(root, plan, report, ensureClosed, "", executableName, hostHash, true, null, true);
            } finally {
                foreach (var p in plan) try { if (p.Source != null) File.Delete(p.Source); } catch { }
            }
            string conflictWarn = DetectThirdPartyConflictWarning(root);
            string compatibility = KnownHost(hostHash)
                ? "兼容性：支持当前主程序。"
                : "兼容性：不支持当前主程序（已按试装流程写入组件；初始化会安全拒绝不支持的主程序并在退出后自动恢复）。";
            string lead = previousPrefix != null ? (previousPrefix + "\r\n") : "";
            string warnTail = !String.IsNullOrEmpty(conflictWarn) ? ("\r\n" + conflictWarn) : "";
            return lead + compatibility + warnTail + "\r\n全部 " + Names.Length + " 个核心组件与配置已写入，原主程序已备份。\r\n请在 15 分钟内手动启动 " + executableName + " 完成启动验证；若初始化失败，退出程序后将自动恢复。";
        }
    }

    // Phase 26D: Read-only detection of third-party brush accelerator coexistence (never modifies/deletes third-party files).
    public static string DetectThirdPartyConflictWarning(string root) {
        try {
            if (String.IsNullOrWhiteSpace(root) || !Directory.Exists(root)) return null;
            var found = new List<string>();
            if (File.Exists(Safe(root, "CSPButterCore.dll")) || File.Exists(Safe(root, "PlugIn/PAINT/CSPButterCore.dll")))
                found.Add("CSPButterCore.dll");
            if (Directory.Exists(Safe(root, ".cspbutter_backup")))
                found.Add(".cspbutter_backup");
            if (found.Count == 0) return null;
            return "提示：检测到同目录存在第三方加速组件痕迹（" + String.Join("、", found) +
                   "）。本项目不会修改或删除第三方文件；若同时启用多套笔刷/液化钩子，建议保留其中一套以避免重复拦截。";
        } catch {
            return null;
        }
    }

    public static InstallReceipt ReadReceipt(string root) {
        string ignored;
        return ReadReceipt(root, out ignored);
    }

    public static InstallReceipt ReadReceipt(string root, out string hash) {
        byte[] bytes = BoundedBytes(Safe(root, ReceiptName));
        hash = Hash(bytes);
        var r = Json.Deserialize<InstallReceipt>(Encoding.UTF8.GetString(bytes).TrimStart('\ufeff'));
        if (r == null || !String.Equals(Path.GetFullPath(r.Target), Path.GetFullPath(root), StringComparison.OrdinalIgnoreCase) ||
            r.Files == null || r.Files.Count < 1 || r.Files.Count > 160 ||
            r.Files.Any(f => f == null) || r.Files.Select(f => f.Name).Distinct().Count() != r.Files.Count ||
            !(r.Files.Any(f => f.Name == "CSPPlusCore.dll") || (r.Files.Any(f => f.Name == "CSPMOD.dll") && r.Files.Any(f => f.Name == "CSPMODVP.dll"))) ||
            r.Files.Any(f => !IsAllowedManagedName(f.Name) ||
                (RetiredVhsvName(f.Name) ? f.After != null || !ValidHash(f.Before)
                    : CanBeCleanedOnInstall(f.Name) ? ((f.After == null && !ValidHash(f.Before)) || (f.After != null && !ValidHash(f.After)))
                    : !ValidHash(f.After)) ||
                (f.Before != null && !ValidHash(f.Before)) ||
                (f.PreserveOnUninstall != (f.Name == SettingsName)) ||
                (f.Name == SettingsName && f.Before != null)) ||
            !BackupPath(r.Backup) || !ValidHash(r.HostHash) ||
            (!String.IsNullOrEmpty(r.InstallationId) && !ValidId(r.InstallationId)) ||
            (r.OriginalExecutableHash != null && !ValidHash(r.OriginalExecutableHash)) ||
            !ValidRetirements(r.Files))
            throw new Exception("安装记录无效。");
        Safe(root, r.Backup);
        ReceiptExecutable(root, r);
        return r;
    }

    public static string Uninstall(string exe, Report report) {
        exe = NormalizeExecutable(exe);
        string root = Root(exe);
        using (LockTarget(root)) {
            string recovered = RecoverPendingLocked(root, report, () => Closed(exe), Path.GetFileName(exe));
            if (recovered != "none" && !File.Exists(Safe(root, ReceiptName)))
                return "已恢复未完成事务。备份和报告保留。";
            var receipt = ReadReceipt(root);
            MatchReceiptTarget(exe, receipt);
            Closed(exe);
            return UninstallFiles(root, report, () => Closed(exe), true, InstallationIdentity(receipt));
        }
    }

    public static string UninstallFiles(string root, Report report, Action ensureClosed, bool preserveSettings = true, string expectedInstallationId = null) {
        root = Path.GetFullPath(root);
        using (LockTarget(root)) {
            if (expectedInstallationId != null && (!File.Exists(Safe(root, ReceiptName)) || InstallationIdentity(ReadReceipt(root)) != expectedInstallationId))
                throw new IOException("安装代次已改变，停止旧操作。");
            if (File.Exists(Safe(root, PendingName))) {
                string ignored;
                var pending = ReadPending(root, out ignored);
                RecoverPendingLocked(root, report, ensureClosed, pending.ExecutableName);
                if (!File.Exists(Safe(root, ReceiptName))) return "已恢复未完成事务。备份和报告保留。";
            }
            string receiptHash = HashFile(Safe(root, ReceiptName));
            var r = ReadReceipt(root);
            if (expectedInstallationId != null && InstallationIdentity(r) != expectedInstallationId)
                throw new IOException("安装代次已改变，停止旧操作。");
            string backup = Safe(root, r.Backup);
            var plan = new List<Plan>();
            foreach (var item in r.Files) {
                if (item.PreserveOnUninstall && (preserveSettings || ExistingHash(Safe(root, item.Name)) != item.After)) {
                    report.Event("user_settings_preserved", item.Name);
                    continue;
                }
                if (ExistingHash(Safe(root, item.Name)) != item.After)
                    throw new Exception("组件已被更改或缺失，停止卸载：" + item.Name);
                string saved = Safe(backup, item.Name);
                if (item.Before != null && ExistingHash(saved) != item.Before)
                    throw new Exception("备份已损坏：" + item.Name);
                plan.Add(new Plan { Name = item.Name, Before = item.After, After = item.Before, Source = saved });
            }
            Apply(root, plan, report, ensureClosed, null, ExecutableName(r), null, false, receiptHash, true);
            return "已恢复安装前状态。备份、个人设置及报告保留。";
        }
    }
}
