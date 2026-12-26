using System;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Collections.Generic;
using System.Diagnostics;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Security.Principal;
using System.Text;
using System.Web.Script.Serialization;
using System.Threading;
using Microsoft.Win32.SafeHandles;

public enum HostSupportState {
    Unknown,
    Supported,
    Unsupported,
    InvalidHost
}

public enum DeploymentOutcome {
    None,
    BlockedUnsupported,
    Installed,
    TrialInstalled,
    Uninstalled,
    Recovered
}

public enum VerificationState {
    NotApplicable,
    Pending,
    Verified,
    Degraded,
    ExpiredUnverified,
    Failed
}

public enum WriteAccessState {
    NotChecked,
    Writable,
    AccessDenied,
    UnknownError
}

public sealed class UnsupportedHostException : Exception {
    public string HostHash { get; private set; }
    public UnsupportedHostException(string message, string hostHash) : base(message) {
        HostHash = hostHash;
    }
}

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
    public string BackupSlot;
    public bool HasBaseline;
    public string BaselineBefore;
    public string BaselineSlot;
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
    public string TrialState;
    public bool StartupDegraded;
    public string LastObservedPhase;
    public string LastObservedUtc;
    public string InstallationId;
    public string HostBackupSlot;
    public string PreviousReceiptHash;
    public string ProductVersion;
    public int VerifiedPid;
    public ulong VerifiedCreationTime100ns;
    public string MonitorWindowStartUtc;
}

public class PendingTransaction {
    public int Schema;
    public string Id, Target, Backup, ExecutableName, HostHash, BeforeReceiptHash, AfterReceiptHash, HostBackupSlot;
    public List<SavedFile> Files;
}

public static class Engine {
    public const string ReceiptName = "CSPPlus-install.json";
    public const string PendingName = "CSPPlus-pending.json";
    public const string SettingsName = "CSPMOD-Idle.ini";
    public const string LegacyAddressTableName = "CSPAddrTable.json";
    public const string ProfilesIndexPath = "profiles/index.json";

    const int SafeMaxDirLength = 244;
    const int SafeMaxFileLength = 256;

    // Default settings aligned with the verified active preference profile.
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

    public static readonly string[] LegacyUpstreamFileNames = {
        "CSPMOD.dll",
        "CSPMODVP.dll",
        "PlugIn/PAINT/AAload.dll",
        "PlugIn/PAINT/SmoothFilter_ReplaceColor.dll"
    };

    public static string[] CoreComponentNames = BaseRequiredComponentNames;
    public static string[] Names = BaseRequiredComponentNames;

    public const string LegacyVhsvDll = "PlugIn/PAINT/CSP_VHSV_Diagnostic.dll";
    public const string LegacyVhsvConfig = "PlugIn/PAINT/CSP_VHSV_Diagnostic.output-path.txt";
    public const string LegacyVhsvHash = "ff39256ac02776c926a54dcba3658812654111530cd705bc30fdf5eb28c18522";

    [StructLayout(LayoutKind.Sequential)]
    internal struct FILETIME_WIN {
        public uint dwLowDateTime;
        public uint dwHighDateTime;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct BY_HANDLE_FILE_INFORMATION {
        public uint FileAttributes;
        public FILETIME_WIN CreationTime;
        public FILETIME_WIN LastAccessTime;
        public FILETIME_WIN LastWriteTime;
        public uint VolumeSerialNumber;
        public uint FileSizeHigh;
        public uint FileSizeLow;
        public uint NumberOfLinks;
        public uint FileIndexHigh;
        public uint FileIndexLow;
    }

    [DllImport("kernel32.dll", SetLastError = true), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    static extern bool GetFileInformationByHandle(SafeFileHandle hFile, out BY_HANDLE_FILE_INFORMATION lpFileInformation);

    static bool SameFileInfo(BY_HANDLE_FILE_INFORMATION a, BY_HANDLE_FILE_INFORMATION b) {
        return a.VolumeSerialNumber == b.VolumeSerialNumber &&
               a.FileIndexHigh == b.FileIndexHigh &&
               a.FileIndexLow == b.FileIndexLow &&
               a.FileSizeHigh == b.FileSizeHigh &&
               a.FileSizeLow == b.FileSizeLow &&
               a.LastWriteTime.dwLowDateTime == b.LastWriteTime.dwLowDateTime &&
               a.LastWriteTime.dwHighDateTime == b.LastWriteTime.dwHighDateTime;
    }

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

    static bool ValidSlotName(string slot) {
        if (String.IsNullOrEmpty(slot) || slot.Length > 32) return false;
        if (slot == "." || slot == "..") return false;
        return slot.All(c => (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-');
    }

    static string ResolveBackupFile(string backupAbs, string slot, string logicalName) {
        if (!String.IsNullOrEmpty(slot)) {
            if (!ValidSlotName(slot)) throw new IOException("Invalid backup slot name.");
            return Safe(backupAbs, slot);
        }
        return Safe(backupAbs, logicalName);
    }

    static bool ValidRetirements(List<SavedFile> files) {
        var retired = files.Where(f => RetiredVhsvName(f.Name)).ToArray();
        if (retired.Length == 0) return true;
        var dll = retired.SingleOrDefault(f => f.Name == LegacyVhsvDll);
        if (dll == null) return false;
        bool validDll = (dll.Before == LegacyVhsvHash && dll.After == null) ||
                        (dll.Before == null && dll.After == LegacyVhsvHash) ||
                        (dll.HasBaseline && dll.BaselineBefore == LegacyVhsvHash && dll.Before == null && dll.After == null);
        return validDll && retired.All(f => !f.PreserveOnUninstall &&
            ((f.Before != null && f.After == null) ||
             (f.Before == null && f.After != null) ||
             (f.HasBaseline && f.BaselineBefore != null && f.Before == null && f.After == null)));
    }

    public static JavaScriptSerializer Json = new JavaScriptSerializer { MaxJsonLength = 8 * 1024 * 1024 };

    public static string Hash(byte[] bytes) {
        using (var h = SHA256.Create()) return Hex(h.ComputeHash(bytes));
    }

    static string Hex(byte[] bytes) {
        return BitConverter.ToString(bytes).Replace("-", "").ToLowerInvariant();
    }

    static readonly int[] TransientRetryDelaysMs = { 25, 50, 75, 100, 150, 200, 250, 300 };

    static bool IsTransientFileLock(Exception ex, bool allowAccessDenied) {
        if (ex == null) return false;
        if (ex is FileNotFoundException || ex is DirectoryNotFoundException || ex is PathTooLongException) return false;
        if (allowAccessDenied && ex is UnauthorizedAccessException) return true;
        var io = ex as IOException;
        if (io == null) return false;
        int hr = io.HResult;
        if ((hr & unchecked((int)0xFFFF0000)) != unchecked((int)0x80070000)) return false;
        int code = hr & 0xFFFF;
        return code == 32 || code == 33 || (allowAccessDenied && code == 5) ||
               code == 1175 || code == 1176 || code == 1177;
    }

    static T RetryTransientIo<T>(Func<T> op, bool allowAccessDenied = false) {
        for (int attempt = 0; ; attempt++) {
            try {
                return op();
            } catch (Exception ex) {
                if (attempt >= TransientRetryDelaysMs.Length || !IsTransientFileLock(ex, allowAccessDenied))
                    throw;
                Thread.Sleep(TransientRetryDelaysMs[attempt]);
            }
        }
    }

    static void RetryTransientIo(Action op, bool allowAccessDenied = false) {
        RetryTransientIo<int>(() => { op(); return 0; }, allowAccessDenied);
    }

    static void DeleteFileRetry(string path) {
        RetryTransientIo(() => {
            if (File.Exists(path)) File.Delete(path);
        }, true);
    }

    public static string HashFile(string path) {
        return RetryTransientIo(() => {
            using (var s = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read))
            using (var h = SHA256.Create()) return Hex(h.ComputeHash(s));
        }, false);
    }

    static string HashStream(FileStream stream, out long bytesRead) {
        stream.Position = 0;
        bytesRead = stream.Length;
        using (var h = SHA256.Create()) return Hex(h.ComputeHash(stream));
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

    // I07: 3-state write access check — never treats unknown I/O or path errors as writable.
    public static WriteAccessState CheckDirectoryWriteAccess(string root, out string detail) {
        detail = null;
        try {
            root = Path.GetFullPath(root);
            if (!Directory.Exists(root)) {
                detail = SetupLang.T("目标目录不存在。", "Target directory does not exist.");
                return WriteAccessState.UnknownError;
            }
            string probe = Safe(root, ".cspplus-w" + Guid.NewGuid().ToString("N").Substring(0, 8) + ".tmp");
            using (new FileStream(probe, FileMode.CreateNew, FileAccess.Write, FileShare.None, 16, FileOptions.DeleteOnClose)) {
                return WriteAccessState.Writable;
            }
        } catch (UnauthorizedAccessException ex) {
            detail = ex.Message;
            return WriteAccessState.AccessDenied;
        } catch (Exception ex) {
            detail = ex.Message;
            return WriteAccessState.UnknownError;
        }
    }

    public static bool CanWriteDirectory(string root) {
        string ignored;
        return CheckDirectoryWriteAccess(root, out ignored) == WriteAccessState.Writable;
    }

    // I06: Pre-flight path budget check before modifying any file or deleting any previous install.
    public static void ValidatePathBudget(string root, IEnumerable<string> managedNames, string executableName) {
        root = Path.GetFullPath(root).TrimEnd('\\', '/');
        string backupRel = "CSPPlus-backups/b-0123456789ab";
        string backupAbs = Path.Combine(root, backupRel.Replace('/', Path.DirectorySeparatorChar));
        if (backupAbs.Length > SafeMaxDirLength) {
            throw new PathTooLongException(SetupLang.F(
                "目标目录路径过长（{0} 字符），备份目录将超出 Windows 路径上限。请将程序移动到较短目录后重试。",
                "Target directory path is too long ({0} chars); backup paths would exceed the Windows path limit. Move the application to a shorter path and try again.",
                root.Length));
        }

        var checkFiles = new List<string> {
            Path.Combine(root, ReceiptName) + ".s01234567",
            Path.Combine(root, PendingName) + ".s01234567",
            Path.Combine(backupAbs, "previous-install-receipt.json"),
            Path.Combine(backupAbs, "next-install-receipt.json"),
            Path.Combine(backupAbs, "host.bak"),
            Path.Combine(backupAbs, "b999.bak")
        };
        if (!String.IsNullOrEmpty(executableName)) {
            checkFiles.Add(Path.Combine(root, executableName));
        }
        foreach (string rel in managedNames) {
            string abs = Path.Combine(root, rel.Replace('/', Path.DirectorySeparatorChar));
            string dir = Path.GetDirectoryName(abs) ?? root;
            if (dir.Length > SafeMaxDirLength) {
                throw new PathTooLongException(SetupLang.F(
                    "组件子目录路径过长（{0} 字符 > {1}），未修改任何文件：{2}",
                    "Component directory path is too long ({0} chars > {1}); no files were modified: {2}",
                    dir.Length, SafeMaxDirLength, rel));
            }
            checkFiles.Add(abs + ".s01234567");
        }
        foreach (string f in checkFiles) {
            if (f.Length > SafeMaxFileLength) {
                throw new PathTooLongException(SetupLang.F(
                    "目标路径加上临时/配置文件名后过长（{0} 字符 > {1}），已在改动前中止。请使用较短安装路径。",
                    "Target path plus component/temporary filenames is too long ({0} chars > {1}); aborted before modifying any files. Please use a shorter path.",
                    f.Length, SafeMaxFileLength));
            }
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
                if (!held) throw new TimeoutException(SetupLang.T("另一个安装、卸载或验证操作正在使用此目录，请稍后重试。", "Another install, uninstall, or verification process is using this directory. Please try again shortly."));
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
        // Use a deterministic ordered JSON array rather than reflected object properties,
        // because .NET Framework reflection cache ordering can vary across Gen2 GC cycles.
        return "legacy:" + Hash(Encoding.UTF8.GetBytes(Json.Serialize(new[] {
            receipt.Target, receipt.Backup, receipt.HostHash, receipt.InstalledUtc,
            ExecutableName(receipt)
        })));
    }

    public static string Safe(string root, string name) {
        if (String.IsNullOrEmpty(name) || Path.IsPathRooted(name)) throw new Exception("Invalid relative path.");
        string prefix = Path.GetFullPath(root).TrimEnd('\\', '/') + Path.DirectorySeparatorChar;
        string path = Path.GetFullPath(Path.Combine(prefix, name.Replace('/', Path.DirectorySeparatorChar)));
        if (!path.StartsWith(prefix, StringComparison.OrdinalIgnoreCase)) throw new Exception("Path outside root.");
        for (string p = path; p != null; p = Path.GetDirectoryName(p))
            if ((File.Exists(p) || Directory.Exists(p)) && (File.GetAttributes(p) & FileAttributes.ReparsePoint) != 0)
                throw new Exception(SetupLang.T("不支持符号链接或目录联接：", "Symbolic links and directory junctions are not supported: ") + p);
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
        if (Hash(bytes) != PackageIdentity.PayloadHash) throw new Exception(SetupLang.T("安装器内嵌文件校验失败。", "Embedded installer payload checksum verification failed."));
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
                throw new Exception(SetupLang.T("组件校验失败：", "Component checksum verification failed: ") + name);
        if (!Data.ContainsKey(ProfilesIndexPath) || Data[ProfilesIndexPath].Length > 256 * 1024 ||
            Hash(Data[ProfilesIndexPath]) != Manifest.ProfilesIndexHash)
            throw new Exception(SetupLang.T("内嵌版本索引校验失败。", "Embedded profile index verification failed."));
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
                throw new Exception(SetupLang.T("内嵌版本配置校验失败：", "Embedded host profile verification failed: ") + pair.Key);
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
                throw new Exception(SetupLang.T("组件校验失败：", "Component checksum verification failed: ") + name);
            result.Add(name, Data[name]);
        }
        if (!Data.ContainsKey(ProfilesIndexPath) || Hash(Data[ProfilesIndexPath]) != Manifest.ProfilesIndexHash)
            throw new Exception(SetupLang.T("版本索引校验失败：", "Profile index verification failed: ") + ProfilesIndexPath);
        result.Add(ProfilesIndexPath, Data[ProfilesIndexPath]);
        foreach (var pair in Manifest.Profiles.OrderBy(kv => kv.Key, StringComparer.Ordinal)) {
            var p = pair.Value;
            if (!Data.ContainsKey(p.ProfileFile) || Hash(Data[p.ProfileFile]) != p.ProfileHash)
                throw new Exception(SetupLang.T("版本配置校验失败：", "Host profile verification failed: ") + p.ProfileFile);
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
            throw new Exception(SetupLang.T(
                "请保存作品并退出所选程序及同目录的绘画程序后安装或卸载。不会强制终止进程。\r\n进程：",
                "Please save your work and close the selected application (and any running host in the same folder) before installing or uninstalling. Processes will not be force-killed.\r\nPID(s): ") +
                String.Join(", ", busy.Select(p => p.Pid.ToString())));
    }

    sealed class ReceiptTargetMismatchException : Exception {
        public ReceiptTargetMismatchException(string message) : base(message) { }
    }

    public static string NormalizeExecutable(string exe) {
        if (String.IsNullOrWhiteSpace(exe)) throw new Exception(SetupLang.T("请选择或输入主程序 EXE 路径。", "Please select or enter the host executable (.exe) path."));
        exe = exe.Trim();
        if (exe.Length >= 2 && exe[0] == '"' && exe[exe.Length - 1] == '"') exe = exe.Substring(1, exe.Length - 2).Trim();
        if (!String.Equals(Path.GetExtension(exe), ".exe", StringComparison.OrdinalIgnoreCase))
            throw new Exception(SetupLang.T("请选择 EXE 文件，文件名不限。", "Please select an executable (.exe) file."));
        return Path.GetFullPath(exe);
    }

    public static string ExecutableName(InstallReceipt receipt) {
        string name = String.IsNullOrEmpty(receipt.ExecutableName) ? "CLIPStudioPaint.exe" : receipt.ExecutableName;
        if (name != Path.GetFileName(name) || name.IndexOfAny(new[] { '/', '\\', ':' }) >= 0 ||
            !String.Equals(Path.GetExtension(name), ".exe", StringComparison.OrdinalIgnoreCase))
            throw new Exception(SetupLang.T("安装记录中的主程序名无效。", "Invalid host executable name in installation receipt."));
        return name;
    }

    public static string ReceiptExecutable(string root, InstallReceipt receipt) {
        return Safe(root, ExecutableName(receipt));
    }

    public static void MatchReceiptTarget(string exe, InstallReceipt receipt) {
        if (!String.Equals(NormalizeExecutable(exe), ReceiptExecutable(receipt.Target, receipt), StringComparison.OrdinalIgnoreCase))
            throw new ReceiptTargetMismatchException(SetupLang.T(
                "此目录已有另一个主程序的安装记录，请选择：",
                "This directory already contains an installation receipt for another executable. Please select: ") + ReceiptExecutable(receipt.Target, receipt));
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
        if (Diagnostics.Machine(exe) != 0x8664) throw new Exception(SetupLang.T("当前组件需要 Windows x64 主程序。", "A Windows 64-bit (x64) host executable is required."));
        Diagnostics.Pe(exe);
    }

    public static void Dependencies(string root) {
        foreach (string name in new[] { "msvcp140.dll", "vcruntime140.dll", "vcruntime140_1.dll" }) {
            string local = Safe(root, name), system = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.System), name);
            string candidate = File.Exists(local) ? local : system;
            if (!File.Exists(candidate) || Diagnostics.Machine(candidate) != 0x8664)
                throw new Exception(SetupLang.F(
                    "缺少 x64 Visual C++ 运行库：{0}。请安装微软 x64 运行库后重试。",
                    "Missing x64 Visual C++ runtime library: {0}. Please install the Microsoft Visual C++ x64 Redistributable and try again.",
                    name));
        }
    }

    class Plan {
        public string Name, Before, After, Source, Stage;
        public bool PreserveOnUninstall;
        public bool HasBaseline;
        public string BaselineBefore;
        public string BaselineSource;
        public bool MetadataOnlyBaseline;
    }

    public sealed class HostReadSession : IDisposable {
        public FileStream Stream { get; private set; }
        public string ExecutablePath { get; private set; }
        public string Sha256 { get; private set; }
        internal BY_HANDLE_FILE_INFORMATION FileInfo;
        public bool HasFileInfo { get; private set; }
        public long HostReads;
        public long HostBytesRead;
        public long BackupBytesRead;

        public static HostReadSession OpenAndHash(string exePath) {
            var session = new HostReadSession { ExecutablePath = Path.GetFullPath(exePath) };
            try {
                session.Stream = new FileStream(session.ExecutablePath, FileMode.Open, FileAccess.Read, FileShare.Read);
                session.HasFileInfo = GetFileInformationByHandle(session.Stream.SafeFileHandle, out session.FileInfo);
                long bytes;
                session.Sha256 = HashStream(session.Stream, out bytes);
                session.HostReads = 1;
                session.HostBytesRead = bytes;
                return session;
            } catch {
                session.Dispose();
                throw;
            }
        }

        public bool MatchesCurrentHandle() {
            if (Stream == null || !HasFileInfo) return false;
            BY_HANDLE_FILE_INFORMATION cur;
            return GetFileInformationByHandle(Stream.SafeFileHandle, out cur) && SameFileInfo(FileInfo, cur);
        }

        public void Dispose() {
            if (Stream != null) {
                Stream.Dispose();
                Stream = null;
            }
        }
    }

    public static long LastHostHashReads;
    public static long LastHostHashBytesRead;
    public static long LastBackupHashBytesRead;

#if TEST
    public static Action<int> BeforeSwap;
    public static Action<string> TransactionCheckpoint;
    public static Action<string, string, string> TestMonitorStarter;
#endif

    static void Put(string source, string destination) {
        RetryTransientIo(() => {
            if (File.Exists(destination)) File.Replace(source, destination, null);
            else File.Move(source, destination);
        }, true);
    }

    static void DurableBytes(string path, byte[] bytes) {
        using (var s = new FileStream(path, FileMode.CreateNew, FileAccess.Write, FileShare.None, 4096, FileOptions.WriteThrough)) {
            s.Write(bytes, 0, bytes.Length);
            s.Flush(true);
        }
    }

    static void DurableCopy(string source, string destination) {
        RetryTransientIo(() => {
            using (var input = new FileStream(source, FileMode.Open, FileAccess.Read, FileShare.Read))
            using (var output = new FileStream(destination, FileMode.CreateNew, FileAccess.Write, FileShare.None, 65536, FileOptions.WriteThrough)) {
                input.CopyTo(output);
                output.Flush(true);
            }
        }, false);
    }

    static string DurableCopyAndHashStream(FileStream input, string destination, out long bytesCopied) {
        input.Position = 0;
        bytesCopied = 0;
        using (var sha = SHA256.Create())
        using (var output = new FileStream(destination, FileMode.CreateNew, FileAccess.Write, FileShare.None, 65536, FileOptions.WriteThrough)) {
            var buf = new byte[65536];
            int n;
            while ((n = input.Read(buf, 0, buf.Length)) > 0) {
                sha.TransformBlock(buf, 0, n, null, 0);
                output.Write(buf, 0, n);
                bytesCopied += n;
            }
            sha.TransformFinalBlock(new byte[0], 0, 0);
            output.Flush(true);
            return Hex(sha.Hash);
        }
    }

    static byte[] BoundedBytes(string path) {
        return RetryTransientIo(() => {
            using (var s = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read)) {
                if (s.Length > 256 * 1024) throw new IOException(SetupLang.T("安装事务记录过大。", "Installation transaction journal exceeds size limit."));
                using (var r = new BinaryReader(s)) return r.ReadBytes((int)s.Length);
            }
        }, false);
    }

    static bool BackupPath(string relative) {
        if (relative == null || !relative.StartsWith("CSPPlus-backups/", StringComparison.Ordinal)) return false;
        string leaf = relative.Substring("CSPPlus-backups/".Length);
        return leaf.Length > 0 && leaf != "." && leaf != ".." && leaf.IndexOfAny(new[] { '/', '\\', ':' }) < 0;
    }

    static bool SavedFileEquals(SavedFile a, SavedFile b) {
        if (ReferenceEquals(a, b)) return true;
        if (a == null || b == null) return false;
        return String.Equals(a.Name, b.Name, StringComparison.Ordinal) &&
               String.Equals(a.Before, b.Before, StringComparison.Ordinal) &&
               String.Equals(a.After, b.After, StringComparison.Ordinal) &&
               a.PreserveOnUninstall == b.PreserveOnUninstall &&
               String.Equals(a.BackupSlot, b.BackupSlot, StringComparison.Ordinal) &&
               a.HasBaseline == b.HasBaseline &&
               String.Equals(a.BaselineBefore, b.BaselineBefore, StringComparison.Ordinal) &&
               String.Equals(a.BaselineSlot, b.BaselineSlot, StringComparison.Ordinal);
    }

    static bool SavedFilesEqual(List<SavedFile> a, List<SavedFile> b) {
        if (ReferenceEquals(a, b)) return true;
        if (a == null || b == null || a.Count != b.Count) return false;
        for (int i = 0; i < a.Count; i++) {
            if (!SavedFileEquals(a[i], b[i])) return false;
        }
        return true;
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
            (!String.IsNullOrEmpty(p.HostBackupSlot) && !ValidSlotName(p.HostBackupSlot)) ||
            p.Files == null || p.Files.Count < 1 || p.Files.Count > 160 ||
            p.Files.Any(f => f == null) || p.Files.Select(f => f.Name).Distinct().Count() != p.Files.Count ||
            p.Files.Any(f => !IsAllowedManagedName(f.Name) ||
                (f.Before != null && !ValidHash(f.Before)) ||
                (f.After != null && !ValidHash(f.After)) ||
                (!String.IsNullOrEmpty(f.BackupSlot) && !ValidSlotName(f.BackupSlot)) ||
                (!String.IsNullOrEmpty(f.BaselineSlot) && !ValidSlotName(f.BaselineSlot)) ||
                (f.BaselineBefore != null && !ValidHash(f.BaselineBefore)) ||
                (f.Before == null && f.After == null && !(f.HasBaseline && f.BaselineBefore != null))) ||
            !ValidRetirements(p.Files))
            throw new IOException(SetupLang.T("未完成事务记录无效，保留现场及备份，停止自动恢复。", "Pending transaction journal is invalid; files and backups were left intact."));
        ExecutableName(new InstallReceipt { ExecutableName = p.ExecutableName });
        var saved = Json.Deserialize<InstallReceipt>(Encoding.UTF8.GetString(BoundedBytes(Safe(Safe(root, p.Backup), "receipt.json"))));
        if (saved == null || saved.InstallationId != p.Id || saved.Target != p.Target || saved.Backup != p.Backup ||
            saved.ExecutableName != p.ExecutableName || saved.OriginalExecutableHash != p.HostHash ||
            !SavedFilesEqual(saved.Files, p.Files))
            throw new IOException(SetupLang.T("待恢复事务与原始备份计划不一致，保留现场并停止恢复。", "Pending transaction does not match backup receipt; recovery stopped."));
        return p;
    }

    static void CheckPendingIdentity(string root, string expected) {
        if (ExistingHash(Safe(root, PendingName)) != expected)
            throw new IOException(SetupLang.T("未完成事务记录发生变化，停止恢复。", "Pending transaction journal changed during recovery."));
    }

    static void ForgetPending(string root, string expected, Report report) {
        string pending = Safe(root, PendingName);
        RetryTransientIo(() => {
            CheckPendingIdentity(root, expected);
            File.Delete(pending);
        }, true);
        report.Event("pending_transaction_cleared", expected);
    }

    static string RecoverPendingLocked(string root, Report report, Action ensureClosed, string executableName, bool forceRollback = false) {
        if (!File.Exists(Safe(root, PendingName))) return "none";
        string journalHash;
        var p = ReadPending(root, out journalHash);
        if (!String.Equals(p.ExecutableName, executableName, StringComparison.OrdinalIgnoreCase))
            throw new IOException(SetupLang.T("未完成事务属于另一个主程序，请先选择：", "Pending transaction belongs to another host executable. Please select: ") + p.ExecutableName);
        ensureClosed();
        string host = Safe(root, p.ExecutableName), backup = Safe(root, p.Backup), marker = Safe(root, ReceiptName);
        string hostBackupPath = ResolveBackupFile(backup, p.HostBackupSlot, p.ExecutableName);
        if (ExistingHash(host) != p.HostHash) throw new IOException(SetupLang.T("未完成事务的主程序已改变，保留备份并停止自动恢复。", "Host executable changed since pending transaction began; recovery stopped."));
        if (p.HostHash != null && ExistingHash(hostBackupPath) != p.HostHash)
            throw new IOException(SetupLang.T("未完成事务的主程序备份损坏，停止自动恢复。", "Host executable backup in pending transaction is corrupted; recovery stopped."));
        string beforeMarker = Safe(backup, "previous-install-receipt.json"), afterMarker = Safe(backup, "next-install-receipt.json");
        if ((p.BeforeReceiptHash != null && ExistingHash(beforeMarker) != p.BeforeReceiptHash) ||
            (p.AfterReceiptHash != null && ExistingHash(afterMarker) != p.AfterReceiptHash))
            throw new IOException(SetupLang.T("未完成事务的安装记录备份损坏。", "Receipt backup in pending transaction is corrupted."));
        string markerHash = ExistingHash(marker);
        if (markerHash != p.BeforeReceiptHash && markerHash != p.AfterReceiptHash)
            throw new IOException(SetupLang.T("安装记录被其他操作修改，停止自动恢复。", "Installation receipt was modified externally; recovery stopped."));
        foreach (var f in p.Files) {
            if (f.Before == null && f.After == null) continue;
            string current = ExistingHash(Safe(root, f.Name));
            if (current != f.Before && current != f.After)
                throw new IOException(SetupLang.T("未完成事务的目标文件被修改，保留现场：", "Target file in pending transaction was modified externally: ") + f.Name);
            if (f.Before != null && ExistingHash(ResolveBackupFile(backup, f.BackupSlot, f.Name)) != f.Before)
                throw new IOException(SetupLang.T("未完成事务的组件备份损坏：", "Component backup in pending transaction is corrupted: ") + f.Name);
        }
        if (!forceRollback && markerHash == p.AfterReceiptHash &&
            p.Files.Where(f => !(f.Before == null && f.After == null)).All(f => ExistingHash(Safe(root, f.Name)) == f.After)) {
            ForgetPending(root, journalHash, report);
            report.Event("pending_transaction_already_committed", p.Id);
            return "committed";
        }
        report.Event("pending_transaction_recovery", p);
        string shortId = p.Id.Substring(0, 8);
        foreach (var f in p.Files.AsEnumerable().Reverse()) {
            if (f.Before == null && f.After == null) continue;
            ensureClosed();
            CheckPendingIdentity(root, journalHash);
            if (ExistingHash(marker) != markerHash)
                throw new IOException(SetupLang.T("恢复期间主程序或安装记录变化，保留剩余恢复状态。", "Host executable or receipt changed during recovery."));
            string destination = Safe(root, f.Name), current = ExistingHash(destination);
            if (current == f.Before) continue;
            if (current != f.After) throw new IOException(SetupLang.T("恢复期间文件发生变化：", "File changed during recovery: ") + f.Name);
            if (f.Before == null) {
                DeleteFileRetry(destination);
            } else {
                string source = ResolveBackupFile(backup, f.BackupSlot, f.Name);
                if (HashFile(source) != f.Before) throw new IOException(SetupLang.T("恢复期间备份变化：", "Backup file changed during recovery: ") + f.Name);
                Directory.CreateDirectory(Path.GetDirectoryName(destination));
                string temp = Safe(root, f.Name + ".r" + shortId);
                if (File.Exists(temp)) {
                    if (HashFile(temp) != f.Before) throw new IOException(SetupLang.T("恢复临时文件已更改：", "Temporary restore file changed: ") + f.Name);
                } else {
                    DurableCopy(source, temp);
                }
                if (HashFile(temp) != f.Before || ExistingHash(destination) != f.After)
                    throw new IOException(SetupLang.T("恢复前校验失败：", "Pre-restore checksum failed: ") + f.Name);
                Put(temp, destination);
            }
            if (ExistingHash(destination) != f.Before) throw new IOException(SetupLang.T("恢复后校验失败：", "Post-restore checksum failed: ") + f.Name);
            report.Event("restored", f.Name);
#if TEST
            if (TransactionCheckpoint != null) TransactionCheckpoint("recovery_file_restored");
#endif
        }
        ensureClosed();
        CheckPendingIdentity(root, journalHash);
        if (ExistingHash(host) != p.HostHash)
            throw new IOException(SetupLang.T("恢复期间主程序或安装记录变化，保留剩余恢复状态。", "Host executable or receipt changed during recovery."));
        if (ExistingHash(marker) != markerHash) throw new IOException(SetupLang.T("恢复安装记录前检测到并发更改。", "Concurrent modification detected before restoring receipt."));
        if (markerHash != p.BeforeReceiptHash) {
            if (p.BeforeReceiptHash == null) {
                DeleteFileRetry(marker);
            } else {
                byte[] bytes = BoundedBytes(beforeMarker);
                if (Hash(bytes) != p.BeforeReceiptHash) throw new IOException(SetupLang.T("原安装记录备份变化。", "Previous receipt backup changed."));
                string temp = marker + ".r" + Guid.NewGuid().ToString("N").Substring(0, 8);
                DurableBytes(temp, bytes);
                Put(temp, marker);
            }
        }
        if (ExistingHash(marker) != p.BeforeReceiptHash ||
            p.Files.Where(f => !(f.Before == null && f.After == null)).Any(f => ExistingHash(Safe(root, f.Name)) != f.Before))
            throw new IOException(SetupLang.T("恢复最终校验失败。", "Final recovery verification failed."));
        ForgetPending(root, journalHash, report);
        report.Event("pending_transaction_restored", p.Id);
        return "restored";
    }

    public static string RecoverPending(string root, Report report, Action ensureClosed, string executableName) {
        using (LockTarget(root))
            return RecoverPendingLocked(root, report, ensureClosed, ExecutableName(new InstallReceipt { ExecutableName = executableName }));
    }

    static void Apply(string root, List<Plan> plan, Report report, Action ensureClosed, string receiptText, string executableName,
                      string expectedHostHash = null, bool checkExpectedHost = false, string expectedReceiptHash = null, bool checkExpectedReceipt = false,
                      bool recordPreviousReceiptOnUpgrade = false, HostReadSession hostSession = null) {
        ensureClosed();
        ValidatePathBudget(root, plan.Select(p => p.Name), executableName);
        string host = Safe(root, executableName);
        string marker = Safe(root, ReceiptName), markerBefore = ExistingHash(marker);
        if (checkExpectedReceipt && markerBefore != expectedReceiptHash)
            throw new IOException(SetupLang.T("安装记录发生变化，停止操作。", "Installation receipt changed unexpectedly; operation aborted."));
        if (File.Exists(Safe(root, PendingName)))
            throw new IOException(SetupLang.T("仍有未完成安装事务，必须先恢复。", "An unfinished installation transaction exists and must be recovered first."));
        byte[] oldMarker = markerBefore == null ? null : BoundedBytes(marker);
        if (oldMarker != null && Hash(oldMarker) != markerBefore)
            throw new IOException(SetupLang.T("读取安装记录期间发生变化。", "Installation receipt changed while reading."));

        // P02: Reuse caller's locked HostReadSession (or open one once here) so the Windows kernel
        // blocks concurrent writers/renames/deletes across the entire transaction with <= 2 host reads total.
        bool ownsHostSession = false;
        FileStream hostLock = null;
        BY_HANDLE_FILE_INFORMATION hostInfoBefore = default(BY_HANDLE_FILE_INFORMATION);
        bool hasHostInfo = false;
        long hostReads = 0, hostBytes = 0, backupBytes = 0;
        if (hostSession != null && hostSession.Stream != null &&
            String.Equals(hostSession.ExecutablePath, Path.GetFullPath(host), StringComparison.OrdinalIgnoreCase)) {
            hostLock = hostSession.Stream;
            hostInfoBefore = hostSession.FileInfo;
            hasHostInfo = hostSession.HasFileInfo;
            hostReads = hostSession.HostReads;
            hostBytes = hostSession.HostBytesRead;
            backupBytes = hostSession.BackupBytesRead;
        }
        LastHostHashReads = hostReads;
        LastHostHashBytesRead = hostBytes;
        LastBackupHashBytesRead = backupBytes;
        string originalHost = null;

        string id = Guid.NewGuid().ToString("N");
        string shortId = id.Substring(0, 12);
        string relative = "CSPPlus-backups/b-" + shortId;
        string backup = Safe(root, relative);
        Directory.CreateDirectory(backup);
        report.Fields["backup"] = backup;

        var stages = new List<Plan>();
        bool journalPublished = false, committed = false;
        string journalHash = null;
        string hostBackupSlot = null;

        try {
            if (hostLock != null || File.Exists(host)) {
                if (hostLock == null) {
                    hostLock = new FileStream(host, FileMode.Open, FileAccess.Read, FileShare.Read);
                    hasHostInfo = GetFileInformationByHandle(hostLock.SafeFileHandle, out hostInfoBefore);
                    ownsHostSession = true;
                }
                hostBackupSlot = "host.bak";
                string copy = Safe(backup, hostBackupSlot);
                long copiedBytes;
                originalHost = DurableCopyAndHashStream(hostLock, copy, out copiedBytes);
                hostReads++;
                hostBytes += copiedBytes;
                LastHostHashReads = hostReads;
                LastHostHashBytesRead = hostBytes;
                if (checkExpectedHost && originalHost != expectedHostHash)
                    throw new Exception(SetupLang.T("选择版本配置后主程序发生变化，请重新检测后安装。", "Host executable changed after profile selection. Please re-check and try again."));
                if (hostSession != null && hostSession.Sha256 != null && originalHost != hostSession.Sha256)
                    throw new Exception(SetupLang.T("主程序内容与预校验摘要不一致，未开始替换组件。", "Host executable content changed since pre-check; no components were modified."));
                long verifiedBackupBytes;
                using (var copyStream = new FileStream(copy, FileMode.Open, FileAccess.Read, FileShare.Read)) {
                    if (HashStream(copyStream, out verifiedBackupBytes) != originalHost)
                        throw new Exception(SetupLang.T("主程序备份校验失败，未开始替换组件。", "Host executable backup checksum failed; no components were modified."));
                }
                backupBytes += verifiedBackupBytes;
                LastBackupHashBytesRead = backupBytes;
                report.Event("executable_backup_verified", new { file = copy, slot = hostBackupSlot, sha256 = originalHost, backupBytesVerified = verifiedBackupBytes });
            } else if (checkExpectedHost && expectedHostHash != null) {
                throw new Exception(SetupLang.T("选择版本配置后主程序发生变化，请重新检测后安装。", "Host executable changed after profile selection. Please re-check and try again."));
            }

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
                TrialPending = originalHost != null && receiptText == "",
                TrialState = (originalHost != null && receiptText == "") ? "pending" : null,
                HostBackupSlot = hostBackupSlot,
                PreviousReceiptHash = (recordPreviousReceiptOnUpgrade && markerBefore != null) ? markerBefore : null,
                ProductVersion = PackageIdentity.Version
            };

            int slotIndex = 0;
            foreach (var p in plan) {
                string dest = Safe(root, p.Name);
                if (!p.MetadataOnlyBaseline && ExistingHash(dest) != p.Before)
                    throw new Exception(SetupLang.T("准备期间文件发生变化：", "File changed during staging: ") + p.Name);

                string beforeSlot = null;
                if (p.Before != null) {
                    beforeSlot = "f" + slotIndex.ToString("D3") + ".bak";
                    string save = Safe(backup, beforeSlot);
                    DurableCopy(dest, save);
                    if (HashFile(save) != p.Before) throw new Exception("Backup hash mismatch.");
                }

                string baselineSlot = null;
                if (p.HasBaseline && p.BaselineBefore != null) {
                    if (p.Before == p.BaselineBefore && beforeSlot != null) {
                        baselineSlot = beforeSlot;
                    } else {
                        if (String.IsNullOrEmpty(p.BaselineSource) || !File.Exists(p.BaselineSource))
                            throw new IOException(SetupLang.T("原始安装前备份缺失，停止自动清理：", "Original pre-install backup missing; stopping before any changes: ") + p.Name);
                        baselineSlot = "b" + slotIndex.ToString("D3") + ".bak";
                        string bsave = Safe(backup, baselineSlot);
                        DurableCopy(p.BaselineSource, bsave);
                        if (HashFile(bsave) != p.BaselineBefore)
                            throw new IOException(SetupLang.T("原始安装前备份损坏，停止自动清理：", "Original pre-install backup corrupted; stopping before any changes: ") + p.Name);
                    }
                }
                slotIndex++;

                receipt.Files.Add(new SavedFile {
                    Name = p.Name,
                    Before = p.Before,
                    After = p.After,
                    PreserveOnUninstall = p.PreserveOnUninstall,
                    BackupSlot = beforeSlot,
                    HasBaseline = p.HasBaseline,
                    BaselineBefore = p.BaselineBefore,
                    BaselineSlot = baselineSlot
                });

                if (!p.MetadataOnlyBaseline && p.After != null) {
                    Directory.CreateDirectory(Path.GetDirectoryName(dest));
                    p.Stage = dest + ".s" + Guid.NewGuid().ToString("N").Substring(0, 8);
                    stages.Add(p);
                    DurableCopy(p.Source, p.Stage);
                    if (HashFile(p.Stage) != p.After) throw new Exception("Staging hash mismatch.");
                }
            }

            if (oldMarker != null) DurableBytes(Safe(backup, "previous-install-receipt.json"), oldMarker);
            byte[] afterMarker = receiptText == null ? null : new UTF8Encoding(false).GetBytes(receiptText.Length == 0 ? Json.Serialize(receipt) : receiptText);
            // I01: Pre-commit validation using the EXACT same validator as ReadReceipt so an unreadable receipt can never be committed.
            if (afterMarker != null) {
                var parsedNext = Json.Deserialize<InstallReceipt>(Encoding.UTF8.GetString(afterMarker).TrimStart('\ufeff'));
                ValidateReceiptObject(root, parsedNext);
                DurableBytes(Safe(backup, "next-install-receipt.json"), afterMarker);
            }
            DurableBytes(Safe(backup, "receipt.json"), new UTF8Encoding(false).GetBytes(Json.Serialize(receipt)));
            report.Event("backup_verified", receipt);

            var journal = new PendingTransaction {
                Schema = 1, Id = id, Target = root, Backup = relative, ExecutableName = executableName, HostHash = originalHost,
                BeforeReceiptHash = markerBefore, AfterReceiptHash = afterMarker == null ? null : Hash(afterMarker),
                HostBackupSlot = hostBackupSlot, Files = receipt.Files
            };
            byte[] journalBytes = new UTF8Encoding(false).GetBytes(Json.Serialize(journal));
            journalHash = Hash(journalBytes);
            string pending = Safe(root, PendingName), journalTemp = pending + ".s" + id.Substring(0, 8);
            try {
                DurableBytes(journalTemp, journalBytes);
                RetryTransientIo(() => File.Move(journalTemp, pending), true);
                journalPublished = true;
            } finally {
                if (File.Exists(journalTemp) && HashFile(journalTemp) == journalHash) DeleteFileRetry(journalTemp);
            }
            report.Event("pending_transaction_published", new { id = id, sha256 = journalHash });
#if TEST
            if (TransactionCheckpoint != null) TransactionCheckpoint("journal_published");
#endif
            int index = 0;
            foreach (var p in plan) {
                if (p.MetadataOnlyBaseline) continue;
                ensureClosed();
                CheckPendingIdentity(root, journalHash);
                if (hostLock != null && hasHostInfo) {
                    BY_HANDLE_FILE_INFORMATION curInfo;
                    if (!GetFileInformationByHandle(hostLock.SafeFileHandle, out curInfo) || !SameFileInfo(hostInfoBefore, curInfo))
                        throw new Exception(SetupLang.T("试装期间主程序或安装记录发生变化，停止替换。", "Host executable or receipt changed during deployment; operation stopped."));
                }
                if (ExistingHash(marker) != markerBefore)
                    throw new Exception(SetupLang.T("试装期间主程序或安装记录发生变化，停止替换。", "Host executable or receipt changed during deployment; operation stopped."));
                string dest = Safe(root, p.Name);
                if (ExistingHash(dest) != p.Before) throw new Exception(SetupLang.T("替换前文件发生变化：", "File changed before swap: ") + p.Name);
#if TEST
                if (BeforeSwap != null) BeforeSwap(index);
#endif
                index++;
                if (p.After == null) {
                    if (File.Exists(dest)) DeleteFileRetry(dest);
                } else {
                    Put(p.Stage, dest);
                }
                if (ExistingHash(dest) != p.After) throw new Exception(SetupLang.T("安装后校验失败：", "Post-install checksum failed: ") + p.Name);
                report.Event("file_applied", new { name = p.Name, sha256 = p.After });
            }
            ensureClosed();
            CheckPendingIdentity(root, journalHash);
            if (hostLock != null) {
                if (hasHostInfo) {
                    BY_HANDLE_FILE_INFORMATION curInfo;
                    if (!GetFileInformationByHandle(hostLock.SafeFileHandle, out curInfo) || !SameFileInfo(hostInfoBefore, curInfo))
                        throw new Exception(SetupLang.T("提交前主程序或安装记录发生变化。", "Host executable or receipt changed before commit."));
                    // If Apply itself opened hostLock (only 1 read so far), perform a final verification read;
                    // if caller already hashed under the same unbroken FileShare.Read lock (2 reads total), handle identity guarantees immutability.
                    if (hostReads < 2) {
                        long verifyBytes;
                        string commitHostHash = HashStream(hostLock, out verifyBytes);
                        hostReads++;
                        hostBytes += verifyBytes;
                        LastHostHashReads = hostReads;
                        LastHostHashBytesRead = hostBytes;
                        if (commitHostHash != originalHost)
                            throw new Exception(SetupLang.T("提交前主程序或安装记录发生变化。", "Host executable or receipt changed before commit."));
                    }
                } else {
                    long verifyBytes;
                    string commitHostHash = HashStream(hostLock, out verifyBytes);
                    hostReads++;
                    hostBytes += verifyBytes;
                    LastHostHashReads = hostReads;
                    LastHostHashBytesRead = hostBytes;
                    if (commitHostHash != originalHost)
                        throw new Exception(SetupLang.T("提交前主程序或安装记录发生变化。", "Host executable or receipt changed before commit."));
                }
            }
            if (ExistingHash(marker) != markerBefore)
                throw new Exception(SetupLang.T("提交前主程序或安装记录发生变化。", "Host executable or receipt changed before commit."));
#if TEST
            if (TransactionCheckpoint != null) TransactionCheckpoint("before_receipt_commit");
#endif
            if (afterMarker == null) {
                if (File.Exists(marker)) DeleteFileRetry(marker);
            } else {
                string temp = marker + ".s" + id.Substring(0, 8);
                DurableBytes(temp, afterMarker);
                Put(temp, marker);
            }
            committed = true;
            if (hostSession != null) {
                hostSession.HostReads = hostReads;
                hostSession.HostBytesRead = hostBytes;
                hostSession.BackupBytesRead = backupBytes;
            }
            report.Fields["hostHashReads"] = LastHostHashReads;
            report.Fields["hostHashBytesRead"] = LastHostHashBytesRead;
            report.Fields["backupHashBytesRead"] = LastBackupHashBytesRead;
            report.Fields["transactionOutcome"] = "committed";
#if TEST
            if (TransactionCheckpoint != null) TransactionCheckpoint("receipt_committed");
#endif
            try { ForgetPending(root, journalHash, report); } catch (Exception e) { report.Event("pending_cleanup_deferred", e.Message); }
            report.Event("transaction_complete", new { backup = backup, installationId = id, hostHashReads = LastHostHashReads, hostHashBytesRead = LastHostHashBytesRead, backupHashBytesRead = LastBackupHashBytesRead });
        } catch (Exception failure) {
            if (ownsHostSession && hostLock != null) { hostLock.Dispose(); hostLock = null; }
            report.Event("transaction_failed", failure.ToString());
            var errors = new List<string>();
            if (committed) {
                // I01: Post-commit failure — new receipt & files are ALREADY committed; NEVER falsely report "restored"!
                report.Fields["rollbackErrors"] = errors;
                report.Fields["transactionOutcome"] = "committed_post_error";
                report.Event("post_commit_error_preserved", new { installationId = id, pendingStillExists = File.Exists(Safe(root, PendingName)) });
                throw new Exception(
                    SetupLang.T(
                        "新版本文件与安装记录已提交，但提交后收尾步骤发生异常；当前安装未回滚。请重新打开安装器清理未完成标记或核验状态。",
                        "New files and installation receipt were already committed, but a post-commit step failed; the installation was NOT rolled back. Re-open the installer to finalize cleanup or verify status.") +
                    "\r\n" + failure.Message + SetupLang.T("\r\n备份：", "\r\nBackup: ") + backup, failure);
            }
            if (journalPublished) try {
                CheckPendingIdentity(root, journalHash);
                RecoverPendingLocked(root, report, ensureClosed, executableName, true);
            } catch (Exception e) { errors.Add(e.Message); }
            string outcome = !journalPublished ? "aborted_before_changes" : (errors.Count == 0 ? "rolled_back" : "rollback_incomplete");
            report.Fields["transactionOutcome"] = outcome;
            report.Fields["rollbackErrors"] = errors;
            report.Event("executable_rollback_check", new {
                unchanged = ExistingHash(host) == originalHost,
                backup = (originalHost != null && hostBackupSlot != null) ? Safe(backup, hostBackupSlot) : null
            });
            report.Event("rollback_result", new { complete = errors.Count == 0, outcome = outcome, errors = errors });
            string headline = !journalPublished
                ? SetupLang.T("操作失败，尚未修改任何目标文件。", "Operation failed before modifying any target files.")
                : (errors.Count == 0
                    ? SetupLang.T("操作失败，本次已替换文件已恢复。", "Operation failed; modified files in this transaction were restored.")
                    : SetupLang.T("操作失败，恢复未完成；请保留备份和 CSPPlus-pending.json 后重试恢复。", "Operation failed and rollback was incomplete. Keep backups and CSPPlus-pending.json, then retry recovery."));
            throw new Exception(headline + "\r\n" + failure.Message + SetupLang.T("\r\n备份：", "\r\nBackup: ") + backup, failure);
        } finally {
            if (ownsHostSession && hostLock != null) hostLock.Dispose();
            foreach (var p in stages) try {
                if (File.Exists(p.Stage) && HashFile(p.Stage) == p.After) DeleteFileRetry(p.Stage);
            } catch (Exception e) { report.Event("stage_cleanup_failed", e.Message); }
        }
    }

    public static string Install(string exe, Report report, bool allowUnsupportedTrial = false, HostReadSession hostSession = null) {
        exe = NormalizeExecutable(exe);
        Supported(exe);
        Closed(exe);
        string root = Root(exe);
        Dependencies(root);
        using (LockTarget(root)) {
            Action closed = () => Closed(exe);
            string message = InstallFiles(root, report, closed, Path.GetFileName(exe), allowUnsupportedTrial, hostSession);
            var receipt = ReadReceipt(root);
            string identity = InstallationIdentity(receipt);
            if (receipt.TrialPending) try {
#if TEST
                if (TestMonitorStarter != null) TestMonitorStarter(root, report.DirectoryPath, identity);
                else TrialMonitor.Start(root, report.DirectoryPath, identity);
#else
                TrialMonitor.Start(root, report.DirectoryPath, identity);
#endif
            } catch (Exception e) {
                report.Event("monitor_start_failed", e.Message);
                RollbackTrialOrUninstall(root, report, closed, identity);
                throw new Exception(SetupLang.T("无法启动试装验证程序，已恢复至升级/安装前状态。", "Failed to start trial startup monitor; restored to pre-install/pre-upgrade state."), e);
            }
            return message;
        }
    }

    // I01: When trial startup or monitor start fails after an upgrade, restore the PREVIOUS working version
    // (including its receipt and InstallationId). For a fresh install, cleanly uninstall back to baseline.
    public static string RollbackTrialOrUninstall(string root, Report report, Action ensureClosed, string expectedInstallationId) {
        root = Path.GetFullPath(root);
        using (LockTarget(root)) {
            if (expectedInstallationId != null && (!File.Exists(Safe(root, ReceiptName)) || InstallationIdentity(ReadReceipt(root)) != expectedInstallationId))
                throw new IOException(SetupLang.T("安装代次已改变，停止旧操作。", "Installation generation changed; previous operation stopped."));
            string receiptHash = HashFile(Safe(root, ReceiptName));
            var r = ReadReceipt(root);
            if (String.IsNullOrEmpty(r.PreviousReceiptHash)) {
                return UninstallFiles(root, report, ensureClosed, false, expectedInstallationId);
            }

            string backup = Safe(root, r.Backup);
            string prevMarkerPath = Safe(backup, "previous-install-receipt.json");
            byte[] prevMarkerBytes = BoundedBytes(prevMarkerPath);
            if (Hash(prevMarkerBytes) != r.PreviousReceiptHash)
                throw new IOException(SetupLang.T("上一版本的安装记录备份损坏，保留现场供人工恢复。", "Previous version receipt backup is corrupted; leaving files intact for manual recovery."));
            string prevReceiptText = new UTF8Encoding(false, true).GetString(prevMarkerBytes).TrimStart('\ufeff');

            var plan = new List<Plan>();
            foreach (var item in r.Files) {
                if (item.Before == null && item.After == null) continue;
                if (item.PreserveOnUninstall && ExistingHash(Safe(root, item.Name)) != item.After) {
                    report.Event("user_settings_preserved", item.Name);
                    continue;
                }
                if (ExistingHash(Safe(root, item.Name)) != item.After)
                    throw new Exception(SetupLang.T("组件已被更改或缺失，停止回滚：", "Component was modified or is missing; rollback stopped: ") + item.Name);
                string saved = item.Before != null ? ResolveBackupFile(backup, item.BackupSlot, item.Name) : null;
                if (item.Before != null && ExistingHash(saved) != item.Before)
                    throw new Exception(SetupLang.T("备份已损坏：", "Backup file is corrupted: ") + item.Name);
                plan.Add(new Plan { Name = item.Name, Before = item.After, After = item.Before, Source = saved });
            }
            Apply(root, plan, report, ensureClosed, prevReceiptText, ExecutableName(r), null, false, receiptHash, true, false);
            report.Event("upgrade_rolled_back_to_previous_version", new { restoredReceiptHash = r.PreviousReceiptHash });
            return SetupLang.T("已自动回滚至升级前的可用版本与原安装记录。", "Automatically rolled back to the previous working version and receipt.");
        }
    }

    public static string InstallFiles(string root, Report report, Action ensureClosed, string executableName = "CLIPStudioPaint.exe", bool allowUnsupportedTrial = false, HostReadSession hostSession = null) {
        root = Path.GetFullPath(root);
        var plan = new List<Plan>();
        HostReadSession localSession = null;
        using (LockTarget(root)) {
            executableName = ExecutableName(new InstallReceipt { ExecutableName = executableName });
            string hostPath = Safe(root, executableName);
            HostReadSession activeSession = hostSession;
            try {
                if (activeSession == null && File.Exists(hostPath)) {
                    localSession = HostReadSession.OpenAndHash(hostPath);
                    activeSession = localSession;
                }
                string hostHash = activeSession != null ? activeSession.Sha256 : null;
                bool knownHost = KnownHost(hostHash);

                // I03: Block unsupported executables by default before modifying any files or touching any prior install.
                if (!knownHost && !allowUnsupportedTrial) {
                    report.Event("unsupported_host_blocked", new { hostSha256 = hostHash, executableName = executableName });
                    throw new UnsupportedHostException(
                        SetupLang.T(
                            "不支持当前主程序，未修改任何文件（原有插件与配置均保持不变）。",
                            "This host application is not supported. No files were modified (existing plugins and settings were left untouched)."),
                        hostHash);
                }

                // I06: Validate full path length budget BEFORE touching backups or files.
                var allPlannedNames = new List<string>(Names);
                allPlannedNames.Add(SettingsName);
                allPlannedNames.Add(LegacyAddressTableName);
                allPlannedNames.AddRange(LegacyUpstreamFileNames);
                ValidatePathBudget(root, allPlannedNames, executableName);

                var selected = PayloadFor(hostHash);
                var expected = selected.ToDictionary(p => p.Key, p => Hash(p.Value));
                RecoverPendingLocked(root, report, ensureClosed, executableName);
                var profile = Profile(hostHash);
                report.Event("host_profile_selected", new {
                    hostSha256 = hostHash,
                    known = knownHost,
                    allowUnsupportedTrial = allowUnsupportedTrial,
                    displayName = profile != null ? profile.DisplayName : null,
                    family = profile != null ? profile.Family : null,
                    version = profile != null ? profile.Version : null,
                    isPacked = profile != null && profile.IsPacked,
                    profileRevision = profile != null ? profile.ProfileRevision : 0,
                    experimental = profile != null && profile.Experimental,
                    profilesIndexSha256 = expected[ProfilesIndexPath]
                });

                // I01 + I02: Single-transaction atomic upgrade — NEVER commit a separate uninstall before deploying.
                // Preserve the true original pre-install baseline even if prior plugin files were modified locally.
                string previousPrefix = null;
                string marker = Safe(root, ReceiptName);
                string expectedReceiptHash = null;
                InstallReceipt oldReceipt = null;
                var oldFilesByName = new Dictionary<string, SavedFile>(StringComparer.Ordinal);
                var oldBaselineHash = new Dictionary<string, string>(StringComparer.Ordinal);
                var oldBaselinePath = new Dictionary<string, string>(StringComparer.Ordinal);
                var localModifiedNames = new List<string>();
                bool isUpgrade = false;

                if (File.Exists(marker)) {
                    expectedReceiptHash = HashFile(marker);
                    oldReceipt = ReadReceipt(root);
                    MatchReceiptTarget(Safe(root, executableName), oldReceipt);
                    isUpgrade = true;
                    string oldBackupAbs = Safe(root, oldReceipt.Backup);

                    foreach (var oldItem in oldReceipt.Files) {
                        oldFilesByName[oldItem.Name] = oldItem;
                        string baseHash = oldItem.HasBaseline ? oldItem.BaselineBefore : oldItem.Before;
                        string basePath = null;
                        if (baseHash != null) {
                            basePath = ResolveBackupFile(oldBackupAbs, oldItem.HasBaseline ? oldItem.BaselineSlot : oldItem.BackupSlot, oldItem.Name);
                            if (!File.Exists(basePath) || HashFile(basePath) != baseHash) {
                                throw new IOException(SetupLang.T(
                                    "旧版安装记录对应的原始备份缺失或已损坏，为保护原文件已停止升级：",
                                    "Original pre-install backup referenced by the previous receipt is missing or corrupted; upgrade aborted to protect original files: ") + oldItem.Name);
                            }
                        }
                        oldBaselineHash[oldItem.Name] = baseHash;
                        oldBaselinePath[oldItem.Name] = basePath;

                        if (!oldItem.PreserveOnUninstall && oldItem.After != null) {
                            string cur = ExistingHash(Safe(root, oldItem.Name));
                            if (cur != oldItem.After) {
                                localModifiedNames.Add(oldItem.Name);
                            }
                        }
                    }

                    if (localModifiedNames.Count > 0) {
                        report.Event("upgrade_detected_local_modifications", new {
                            previousId = oldReceipt.InstallationId,
                            modifiedCount = localModifiedNames.Count,
                            modifiedFiles = localModifiedNames.Take(20).ToArray()
                        });
                        previousPrefix = SetupLang.T(
                            "检测到旧插件文件曾被手工修改，已按单事务原子升级并分别保留原始安装前基线与本地修改备份（个人设置已保留）。",
                            "Local modifications to previous plugin files were detected; upgraded atomically in a single transaction while archiving local edits and preserving the original pre-install baseline (settings preserved).");
                    } else {
                        report.Event("single_transaction_upgrade_planned", new {
                            previousId = oldReceipt.InstallationId,
                            previousHostHash = oldReceipt.HostHash,
                            currentHostHash = hostHash
                        });
                        previousPrefix = SetupLang.T(
                            "已按单事务原子升级并自动清理旧版插件（保留个人设置、上一版本回滚点与原始备份）。",
                            "Upgraded atomically in a single transaction and retired older plugin files (preserving personal settings, previous-version rollback, and original baseline backups).");
                    }
                }

                string payload = Path.Combine(report.DirectoryPath, "payload");
                Directory.CreateDirectory(payload);
                var plannedNames = new HashSet<string>(StringComparer.Ordinal);

                foreach (string name in Names) {
                    plannedNames.Add(name);
                    string source = Safe(payload, name);
                    Directory.CreateDirectory(Path.GetDirectoryName(source));
                    File.WriteAllBytes(source, selected[name]);
                    if (HashFile(source) != expected[name]) throw new Exception("Payload changed.");

                    string currentHash = ExistingHash(Safe(root, name));
                    bool hasOld = oldFilesByName.ContainsKey(name);
                    plan.Add(new Plan {
                        Name = name,
                        Before = currentHash,
                        After = expected[name],
                        Source = source,
                        HasBaseline = true,
                        BaselineBefore = hasOld ? oldBaselineHash[name] : currentHash,
                        BaselineSource = hasOld ? oldBaselinePath[name] : (currentHash != null ? Safe(root, name) : null)
                    });
                }

                if (!File.Exists(Safe(root, SettingsName))) {
                    plannedNames.Add(SettingsName);
                    string source = Safe(payload, SettingsName);
                    File.WriteAllBytes(source, DefaultSettings);
                    plan.Add(new Plan {
                        Name = SettingsName,
                        Before = null,
                        After = Hash(DefaultSettings),
                        Source = source,
                        PreserveOnUninstall = true,
                        HasBaseline = true,
                        BaselineBefore = null
                    });
                } else if (oldFilesByName.ContainsKey(SettingsName)) {
                    // Keep settings marked preserved in new receipt metadata without touching disk bytes.
                    plannedNames.Add(SettingsName);
                    string curSettings = ExistingHash(Safe(root, SettingsName));
                    plan.Add(new Plan {
                        Name = SettingsName,
                        Before = curSettings,
                        After = curSettings,
                        PreserveOnUninstall = true,
                        HasBaseline = true,
                        BaselineBefore = oldBaselineHash[SettingsName],
                        BaselineSource = oldBaselinePath[SettingsName],
                        MetadataOnlyBaseline = true
                    });
                }

                // Retire files owned by previous receipt that are no longer part of Names (e.g., removed filters or legacy v1 DLLs).
                if (isUpgrade) {
                    foreach (var oldItem in oldReceipt.Files) {
                        if (plannedNames.Contains(oldItem.Name) || oldItem.PreserveOnUninstall) continue;
                        plannedNames.Add(oldItem.Name);
                        string curHash = ExistingHash(Safe(root, oldItem.Name));
                        string origBase = oldBaselineHash[oldItem.Name];
                        string origPath = oldBaselinePath[oldItem.Name];
                        if (curHash != null) {
                            plan.Add(new Plan {
                                Name = oldItem.Name,
                                Before = curHash,
                                After = null,
                                HasBaseline = true,
                                BaselineBefore = origBase,
                                BaselineSource = origPath
                            });
                        } else if (origBase != null) {
                            // Already retired in previous install; carry baseline forward so future Uninstall restores it.
                            plan.Add(new Plan {
                                Name = oldItem.Name,
                                Before = null,
                                After = null,
                                HasBaseline = true,
                                BaselineBefore = origBase,
                                BaselineSource = origPath,
                                MetadataOnlyBaseline = true
                            });
                        }
                    }
                }

                // Retire unreceipted legacy v1 CSPAddrTable.json and stray upstream DLLs in the same transaction.
                if (!plannedNames.Contains(LegacyAddressTableName)) {
                    string legacyAddrHash = ExistingHash(Safe(root, LegacyAddressTableName));
                    if (legacyAddrHash != null) {
                        plannedNames.Add(LegacyAddressTableName);
                        plan.Add(new Plan {
                            Name = LegacyAddressTableName, Before = legacyAddrHash, After = null,
                            HasBaseline = true, BaselineBefore = legacyAddrHash, BaselineSource = Safe(root, LegacyAddressTableName)
                        });
                        report.Event("legacy_addr_table_cleanup_planned", new { sha256 = legacyAddrHash });
                    }
                }
                foreach (string legacyName in LegacyUpstreamFileNames) {
                    if (plannedNames.Contains(legacyName)) continue;
                    string legacyHash = ExistingHash(Safe(root, legacyName));
                    if (legacyHash != null) {
                        plannedNames.Add(legacyName);
                        plan.Add(new Plan {
                            Name = legacyName, Before = legacyHash, After = null,
                            HasBaseline = true, BaselineBefore = legacyHash, BaselineSource = Safe(root, legacyName)
                        });
                        report.Event("legacy_upstream_cleanup_planned", new { name = legacyName, sha256 = legacyHash });
                    }
                }

                try {
                    if (knownHost && !plannedNames.Contains(LegacyVhsvDll)) {
                        string legacy = ExistingHash(Safe(root, LegacyVhsvDll));
                        if (legacy != null) {
                            if (legacy != LegacyVhsvHash)
                                throw new Exception(SetupLang.T(
                                    "独立 V-HSV 组件不是已核验的 0.1.25，未修改安装目录。请保留该组件并先核对其版本。",
                                    "Standalone V-HSV component does not match verified v0.1.25; target directory was not modified."));
                            plan.Add(new Plan {
                                Name = LegacyVhsvDll, Before = legacy, After = null,
                                HasBaseline = true, BaselineBefore = legacy, BaselineSource = Safe(root, LegacyVhsvDll)
                            });
                            string sidecar = ExistingHash(Safe(root, LegacyVhsvConfig));
                            if (sidecar != null && !plannedNames.Contains(LegacyVhsvConfig)) {
                                plan.Add(new Plan {
                                    Name = LegacyVhsvConfig, Before = sidecar, After = null,
                                    HasBaseline = true, BaselineBefore = sidecar, BaselineSource = Safe(root, LegacyVhsvConfig)
                                });
                            }
                            report.Event("vhsv_standalone_migration_planned", new { version = "0.1.25", sha256 = legacy, restoreOnUninstall = true });
                        }
                    }
                    Apply(root, plan, report, ensureClosed, "", executableName, hostHash, true, expectedReceiptHash, true, isUpgrade, activeSession);
                } finally {
                    foreach (var p in plan) try { if (p.Source != null) File.Delete(p.Source); } catch { }
                }

                string conflictWarn = DetectThirdPartyConflictWarning(root);
                string compatibility = knownHost
                    ? SetupLang.T("兼容性：支持当前主程序。", "Compatibility: This host application is supported.")
                    : SetupLang.T(
                        "兼容性：不支持当前主程序（已按实验性试装写入组件；初始化将安全拒绝并在退出后自动恢复）。",
                        "Compatibility: This host application is not supported (components were deployed in experimental trial mode; initialization will safely decline and auto-restore after exit).");
                string lead = previousPrefix != null ? (previousPrefix + "\r\n") : "";
                string warnTail = !String.IsNullOrEmpty(conflictWarn) ? ("\r\n" + conflictWarn) : "";
                return lead + compatibility + warnTail + SetupLang.F(
                    "\r\n全部 {0} 个核心组件与配置已写入，原主程序已备份。\r\n请在 15 分钟内启动 {1} 并保持运行至少 10 秒完成启动验证；若初始化失败，退出程序后将自动恢复。",
                    "\r\nAll {0} core components and runtime profiles have been installed, and original files were backed up.\r\nPlease launch {1} within 15 minutes and keep it open for 10 seconds to finish startup verification; if initialization fails, files will automatically restore after exit.",
                    Names.Length, executableName);
            } finally {
                if (localSession != null) localSession.Dispose();
            }
        }
    }

    public static string DetectThirdPartyConflictWarning(string root) {
        try {
            if (String.IsNullOrWhiteSpace(root) || !Directory.Exists(root)) return null;
            var found = new List<string>();
            if (File.Exists(Safe(root, "CSPButterCore.dll")) || File.Exists(Safe(root, "PlugIn/PAINT/CSPButterCore.dll")))
                found.Add("CSPButterCore.dll");
            if (Directory.Exists(Safe(root, ".cspbutter_backup")))
                found.Add(".cspbutter_backup");
            if (found.Count == 0) return null;
            return SetupLang.F(
                "提示：检测到同目录存在第三方加速组件痕迹（{0}）。本项目不会修改或删除第三方文件；若同时启用多套笔刷/液化钩子，建议保留其中一套以避免重复拦截。",
                "Notice: Third-party acceleration components were detected in this directory ({0}). This installer will not modify or delete third-party files; keeping only one brush/liquify hook suite enabled is recommended to avoid duplicate hooks.",
                String.Join(SetupLang.T("、", ", "), found));
        } catch {
            return null;
        }
    }

    // I01: Unified receipt validator shared by BOTH pre-commit Apply() and ReadReceipt().
    public static void ValidateReceiptObject(string root, InstallReceipt r) {
        if (r == null || !String.Equals(Path.GetFullPath(r.Target), Path.GetFullPath(root), StringComparison.OrdinalIgnoreCase) ||
            r.Files == null || r.Files.Count < 1 || r.Files.Count > 160 ||
            r.Files.Any(f => f == null) || r.Files.Select(f => f.Name).Distinct().Count() != r.Files.Count ||
            !(r.Files.Any(f => f.Name == "CSPPlusCore.dll" && ValidHash(f.After)) ||
              (r.Files.Any(f => f.Name == "CSPMOD.dll" && ValidHash(f.After)) && r.Files.Any(f => f.Name == "CSPMODVP.dll" && ValidHash(f.After)))) ||
            r.Files.Any(f => !IsAllowedManagedName(f.Name) ||
                (!String.IsNullOrEmpty(f.BackupSlot) && !ValidSlotName(f.BackupSlot)) ||
                (!String.IsNullOrEmpty(f.BaselineSlot) && !ValidSlotName(f.BaselineSlot)) ||
                (f.BaselineBefore != null && !ValidHash(f.BaselineBefore)) ||
                (f.Before != null && !ValidHash(f.Before)) ||
                (f.PreserveOnUninstall != (f.Name == SettingsName)) ||
                (RetiredVhsvName(f.Name)
                    ? (f.After != null || (!ValidHash(f.Before) && !(f.HasBaseline && ValidHash(f.BaselineBefore))))
                    : (f.After == null
                        ? (f.PreserveOnUninstall || (!ValidHash(f.Before) && !(f.HasBaseline && ValidHash(f.BaselineBefore))))
                        : !ValidHash(f.After)))) ||
            !BackupPath(r.Backup) || !ValidHash(r.HostHash) ||
            (!String.IsNullOrEmpty(r.HostBackupSlot) && !ValidSlotName(r.HostBackupSlot)) ||
            (!String.IsNullOrEmpty(r.PreviousReceiptHash) && !ValidHash(r.PreviousReceiptHash)) ||
            (!String.IsNullOrEmpty(r.InstallationId) && !ValidId(r.InstallationId)) ||
            (r.OriginalExecutableHash != null && !ValidHash(r.OriginalExecutableHash)) ||
            !ValidRetirements(r.Files))
            throw new Exception(SetupLang.T("安装记录无效。", "Installation receipt is invalid."));
        Safe(root, r.Backup);
        ReceiptExecutable(root, r);
    }

    public static InstallReceipt ReadReceipt(string root) {
        string ignored;
        return ReadReceipt(root, out ignored);
    }

    public static InstallReceipt ReadReceipt(string root, out string hash) {
        byte[] bytes = BoundedBytes(Safe(root, ReceiptName));
        hash = Hash(bytes);
        var r = Json.Deserialize<InstallReceipt>(Encoding.UTF8.GetString(bytes).TrimStart('\ufeff'));
        ValidateReceiptObject(root, r);
        return r;
    }

    static void WriteReceiptAtomicLocked(string root, InstallReceipt receipt, string expectedReceiptHash, string expectedInstallationId) {
        ValidateReceiptObject(root, receipt);
        string path = Safe(root, ReceiptName);
        string temp = path + ".u" + Guid.NewGuid().ToString("N").Substring(0, 8);
        try {
            byte[] bytes = new UTF8Encoding(false).GetBytes(Json.Serialize(receipt));
            DurableBytes(temp, bytes);
            if (ExistingHash(path) != expectedReceiptHash || InstallationIdentity(ReadReceipt(root)) != expectedInstallationId)
                throw new IOException(SetupLang.T("安装代次或记录已改变，操作已停止。", "Installation generation or receipt changed; operation stopped."));
            Put(temp, path);
        } finally {
            if (File.Exists(temp)) DeleteFileRetry(temp);
        }
    }

    // I05: Re-attach a fresh TrialMonitor to an existing pending/lost/expired receipt without overwriting backups.
    public static string ResumeTrialMonitor(string exe, Report report, string expectedInstallationId = null) {
        exe = NormalizeExecutable(exe);
        string root = Root(exe);
        using (LockTarget(root)) {
            string receiptHash;
            var r = ReadReceipt(root, out receiptHash);
            MatchReceiptTarget(exe, r);
            string actualId = InstallationIdentity(r);
            if (!String.IsNullOrEmpty(expectedInstallationId) && !String.Equals(actualId, expectedInstallationId, StringComparison.OrdinalIgnoreCase))
                throw new IOException(SetupLang.T("安装代次不匹配，无法恢复旧代次监测。", "Installation generation mismatch; cannot resume monitor for an older installation."));
            if (!r.TrialPending)
                return SetupLang.T("当前安装已完成验证，无需重启监测。", "This installation is already verified; no monitor restart is needed.");
            r.TrialState = "pending";
            r.TrialFailure = null;
            r.MonitorWindowStartUtc = DateTime.UtcNow.ToString("o");
            WriteReceiptAtomicLocked(root, r, receiptHash, actualId);
            report.Event("trial_monitor_resumed", new { installationId = actualId, windowStartUtc = r.MonitorWindowStartUtc });
#if TEST
            if (TestMonitorStarter != null) TestMonitorStarter(root, report.DirectoryPath, actualId);
            else TrialMonitor.Start(root, report.DirectoryPath, actualId);
#else
            TrialMonitor.Start(root, report.DirectoryPath, actualId);
#endif
            return SetupLang.F(
                "已重新启动后台验证监测（2 小时窗口）。请启动 {0} 并保持运行 10 秒完成验证。",
                "Restarted background verification monitor (2-hour window). Launch {0} and keep it open for 10 seconds to finalize verification.",
                ExecutableName(r));
        }
    }

    // I05: Explicit user confirmation to keep a pending/expired installation without rolling back.
    public static string ConfirmKeepInstall(string exe, Report report, string expectedInstallationId = null) {
        exe = NormalizeExecutable(exe);
        string root = Root(exe);
        using (LockTarget(root)) {
            string receiptHash;
            var r = ReadReceipt(root, out receiptHash);
            MatchReceiptTarget(exe, r);
            string actualId = InstallationIdentity(r);
            if (!String.IsNullOrEmpty(expectedInstallationId) && !String.Equals(actualId, expectedInstallationId, StringComparison.OrdinalIgnoreCase))
                throw new IOException(SetupLang.T("安装代次不匹配，操作已停止。", "Installation generation mismatch; operation stopped."));
            if (!r.TrialPending)
                return SetupLang.T("当前安装已处于保留/已验证状态。", "This installation is already verified or confirmed.");
            r.TrialPending = false;
            r.TrialFailure = null;
            r.TrialState = "confirmed_by_user";
            WriteReceiptAtomicLocked(root, r, receiptHash, actualId);
            report.Event("trial_confirmed_kept_by_user", new { installationId = actualId });
            return SetupLang.T(
                "已按您的确认保留当前安装，并保留全部备份与卸载恢复能力。",
                "Confirmed to keep the current installation; all backups and uninstall restoration remain intact.");
        }
    }

    // I05: Explicit user action to restore previous version (on upgrade) or uninstall (on fresh install) from pending/expired state.
    public static string RestoreTrialInstall(string exe, Report report, string expectedInstallationId = null) {
        exe = NormalizeExecutable(exe);
        string root = Root(exe);
        using (LockTarget(root)) {
            if (File.Exists(Safe(root, PendingName)))
                throw new IOException(SetupLang.T(
                    "检测到未完成的安装或卸载事务（CSPPlus-pending.json）。请先关闭主程序并重新执行上次安装或卸载以完成恢复。",
                    "An interrupted install or uninstall transaction (CSPPlus-pending.json) is present. Close the host app and repeat the original install or uninstall first."));
            var r = ReadReceipt(root);
            MatchReceiptTarget(exe, r);
            string actualId = InstallationIdentity(r);
            if (!String.IsNullOrEmpty(expectedInstallationId) && !String.Equals(actualId, expectedInstallationId, StringComparison.OrdinalIgnoreCase))
                throw new IOException(SetupLang.T("安装代次不匹配，停止还原旧代次。", "Installation generation mismatch; refused to restore a different generation."));
            if (!r.TrialPending)
                throw new IOException(SetupLang.T(
                    "当前安装已完成验证或已确认保留，不能执行试装回滚。如需移除插件，请使用常规卸载（--uninstall）。",
                    "This installation is already verified or confirmed kept and cannot be rolled back with --restore-trial. Use regular uninstall (--uninstall) to remove the plug-in."));
            Closed(exe);
            return RollbackTrialOrUninstall(root, report, () => Closed(exe), actualId);
        }
    }

    public static string Uninstall(string exe, Report report) {
        exe = NormalizeExecutable(exe);
        string root = Root(exe);
        using (LockTarget(root)) {
            string recovered = RecoverPendingLocked(root, report, () => Closed(exe), Path.GetFileName(exe));
            if (recovered != "none" && !File.Exists(Safe(root, ReceiptName)))
                return SetupLang.T("已恢复未完成事务。备份和报告保留。", "Recovered unfinished transaction. Backups and reports were preserved.");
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
                throw new IOException(SetupLang.T("安装代次已改变，停止旧操作。", "Installation generation changed; previous operation stopped."));
            if (File.Exists(Safe(root, PendingName))) {
                string ignored;
                var pending = ReadPending(root, out ignored);
                RecoverPendingLocked(root, report, ensureClosed, pending.ExecutableName);
                if (!File.Exists(Safe(root, ReceiptName)))
                    return SetupLang.T("已恢复未完成事务。备份和报告保留。", "Recovered unfinished transaction. Backups and reports were preserved.");
            }
            string receiptHash = HashFile(Safe(root, ReceiptName));
            var r = ReadReceipt(root);
            if (expectedInstallationId != null && InstallationIdentity(r) != expectedInstallationId)
                throw new IOException(SetupLang.T("安装代次已改变，停止旧操作。", "Installation generation changed; previous operation stopped."));
            string backup = Safe(root, r.Backup);
            var plan = new List<Plan>();
            foreach (var item in r.Files) {
                if (item.PreserveOnUninstall && (preserveSettings || ExistingHash(Safe(root, item.Name)) != item.After)) {
                    report.Event("user_settings_preserved", item.Name);
                    continue;
                }
                string currentOnDisk = ExistingHash(Safe(root, item.Name));
                if (currentOnDisk != item.After)
                    throw new Exception(SetupLang.T("组件已被更改或缺失，停止卸载：", "Component was modified or is missing; uninstall stopped: ") + item.Name);
                // I02: Restore true original pre-install baseline if carried forward across upgrades!
                string restoreHash = item.HasBaseline ? item.BaselineBefore : item.Before;
                string restoreSlot = item.HasBaseline ? item.BaselineSlot : item.BackupSlot;
                string saved = restoreHash != null ? ResolveBackupFile(backup, restoreSlot, item.Name) : null;
                if (restoreHash != null && ExistingHash(saved) != restoreHash)
                    throw new Exception(SetupLang.T("备份已损坏：", "Backup file is corrupted: ") + item.Name);
                if (currentOnDisk == restoreHash) continue;
                plan.Add(new Plan { Name = item.Name, Before = currentOnDisk, After = restoreHash, Source = saved });
            }
            if (plan.Count == 0) {
                if (ExistingHash(Safe(root, ReceiptName)) != receiptHash)
                    throw new IOException(SetupLang.T("安装记录发生变化，停止操作。", "Installation receipt changed unexpectedly; operation aborted."));
                DeleteFileRetry(Safe(root, ReceiptName));
            } else {
                Apply(root, plan, report, ensureClosed, null, ExecutableName(r), null, false, receiptHash, true, false);
            }
            return SetupLang.T("已恢复安装前状态。备份、个人设置及报告保留。", "Restored to pre-install state. Backups, personal settings, and reports were preserved.");
        }
    }
}
