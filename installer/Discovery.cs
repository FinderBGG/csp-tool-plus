using System;
using System.IO;
using System.Linq;
using System.Collections.Generic;
using System.Diagnostics;
using System.Text;
using Microsoft.Win32;

public class InstallHint {
    public string Path, Source;
    public bool Exact;
    public InstallHint(string path, string source, bool exact = false) {
        Path = path; Source = source; Exact = exact;
    }
}

public class DiscoveredTarget {
    public string Path;
    public List<string> Sources = new List<string>();
}

public class DiscoveryResult {
    public List<DiscoveredTarget> Targets = new List<DiscoveredTarget>();
    public List<string> Warnings = new List<string>();
    public int DirectoriesVisited;
    public bool SearchLimited;
}

public static class Discovery {
    static string RecentFile {
        get {
            return System.IO.Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                "CSPPlus", "setup-target.txt");
        }
    }

    public static void Remember(string path) {
        try {
            path = Engine.NormalizeExecutable(path);
            if (!File.Exists(path)) return;
            string file = RecentFile;
            Directory.CreateDirectory(System.IO.Path.GetDirectoryName(file));
            string temp = file + "." + Guid.NewGuid().ToString("N") + ".tmp";
            try {
                File.WriteAllText(temp, path, new UTF8Encoding(false));
                if (File.Exists(file)) File.Replace(temp, file, null);
                else File.Move(temp, file);
            } finally {
                if (File.Exists(temp)) File.Delete(temp);
            }
        } catch { }
    }

    public static string ExecutableFromCommand(string value) {
        if (String.IsNullOrWhiteSpace(value)) return null;
        value = Environment.ExpandEnvironmentVariables(value.Trim());
        if (value.StartsWith("\"", StringComparison.Ordinal)) {
            int end = value.IndexOf('"', 1);
            return end > 1 ? value.Substring(1, end - 1) : null;
        }
        if (File.Exists(value) && String.Equals(System.IO.Path.GetExtension(value), ".exe", StringComparison.OrdinalIgnoreCase))
            return value;
        int at = value.IndexOf(".exe", StringComparison.OrdinalIgnoreCase);
        return at < 0 ? null : value.Substring(0, at + 4);
    }

    static bool Product(string text) {
        text = (text ?? "").ToLowerInvariant();
        return text.Contains("clip studio") || text.Contains("clipstudio") || text.Contains("celsys") ||
               text.Contains("udmpaint") || text.Contains("udongman") || text.Contains("unicorn") ||
               text.Contains("优动漫");
    }

    static void RegistryHints(List<InstallHint> hints, DiscoveryResult result) {
        foreach (var hive in new[] { RegistryHive.CurrentUser, RegistryHive.LocalMachine })
            foreach (var view in new[] { RegistryView.Registry64, RegistryView.Registry32 })
                try {
                    using (var root = RegistryKey.OpenBaseKey(hive, view)) {
                        foreach (string exe in TargetProcesses.KnownExecutables)
                            using (var key = root.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\App Paths\" + exe)) {
                                if (key == null) continue;
                                hints.Add(new InstallHint(ExecutableFromCommand(key.GetValue("") as string), SetupLang.T("注册表 App Paths", "Registry App Paths"), true));
                                var directory = key.GetValue("Path") as string;
                                if (!String.IsNullOrWhiteSpace(directory)) hints.Add(new InstallHint(directory, SetupLang.T("注册表 App Paths", "Registry App Paths")));
                            }
                        using (var uninstall = root.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Uninstall"))
                            if (uninstall != null)
                                foreach (string name in uninstall.GetSubKeyNames().Take(3000))
                                    try {
                                        using (var key = uninstall.OpenSubKey(name)) {
                                            if (key == null || !Product((key.GetValue("DisplayName") as string) + " " + name)) continue;
                                            string location = key.GetValue("InstallLocation") as string;
                                            if (!String.IsNullOrWhiteSpace(location)) hints.Add(new InstallHint(location, SetupLang.T("注册表安装目录", "Registry InstallLocation")));
                                            string icon = ExecutableFromCommand(key.GetValue("DisplayIcon") as string);
                                            if (!String.IsNullOrEmpty(icon)) {
                                                if (TargetProcesses.KnownExecutables.Contains(System.IO.Path.GetFileName(icon), StringComparer.OrdinalIgnoreCase))
                                                    hints.Add(new InstallHint(icon, SetupLang.T("注册表程序图标", "Registry DisplayIcon"), true));
                                                hints.Add(new InstallHint(System.IO.Path.GetDirectoryName(icon), SetupLang.T("注册表程序目录", "Registry App Folder")));
                                            }
                                        }
                                    } catch { }
                    }
                } catch (Exception e) {
                    result.Warnings.Add(SetupLang.T("注册表 ", "Registry ") + hive + " / " + view + SetupLang.T("：", ": ") + e.Message);
                }
    }

    public static DiscoveryResult Find() {
        var result = new DiscoveryResult();
        var hints = new List<InstallHint>();
        try {
            if (File.Exists(RecentFile) && new FileInfo(RecentFile).Length < 65536)
                hints.Add(new InstallHint(File.ReadAllText(RecentFile), SetupLang.T("上次选择", "Recent Selection"), true));
        } catch { }
        foreach (var row in TargetProcesses.Observe(null))
            if (row.Executable != null) hints.Add(new InstallHint(row.Executable, SetupLang.T("正在运行", "Running Process"), true));
        RegistryHints(hints, result);
        var bases = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var folder in new[] { Environment.SpecialFolder.ProgramFiles, Environment.SpecialFolder.ProgramFilesX86, Environment.SpecialFolder.LocalApplicationData }) {
            var value = Environment.GetFolderPath(folder);
            if (!String.IsNullOrEmpty(value)) bases.Add(value);
        }
        foreach (var drive in DriveInfo.GetDrives())
            try {
                if (drive.DriveType == DriveType.Fixed && drive.IsReady) {
                    string disk = drive.RootDirectory.FullName;
                    bases.Add(disk);
                    foreach (string folder in new[] { "Program Files", "Program Files (x86)", "Programs", "Apps", "Software", "软件" })
                        bases.Add(System.IO.Path.Combine(disk, folder));
                }
            } catch { }
        foreach (string parent in bases)
            try {
                if (!Directory.Exists(parent)) continue;
                foreach (string directory in Directory.EnumerateDirectories(parent).Take(2000))
                    if (Product(System.IO.Path.GetFileName(directory)))
                        hints.Add(new InstallHint(directory, SetupLang.T("常见安装目录", "Common Install Directory")));
            } catch (Exception e) {
                result.Warnings.Add(SetupLang.T("目录搜索：", "Directory scan: ") + e.Message);
            }
        return Scan(hints, result);
    }

    public static DiscoveryResult Scan(IEnumerable<InstallHint> hints, DiscoveryResult result = null, int maxDirectories = 2500) {
        result = result ?? new DiscoveryResult();
        var clock = Stopwatch.StartNew();
        var found = new Dictionary<string, DiscoveredTarget>(StringComparer.OrdinalIgnoreCase);
        Action<string, string> add = (path, source) => {
            try {
                path = Engine.NormalizeExecutable(path);
                if (!File.Exists(path)) return;
                DiscoveredTarget target;
                if (!found.TryGetValue(path, out target)) {
                    target = new DiscoveredTarget { Path = path };
                    found.Add(path, target);
                    result.Targets.Add(target);
                }
                if (!target.Sources.Contains(source)) target.Sources.Add(source);
            } catch { }
        };
        var queue = new Queue<Tuple<string, string, int>>();
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var hint in hints)
            try {
                if (hint == null || String.IsNullOrWhiteSpace(hint.Path)) continue;
                string path = Environment.ExpandEnvironmentVariables(hint.Path.Trim().Trim('"'));
                if (hint.Exact) { add(path, hint.Source); continue; }
                path = System.IO.Path.GetFullPath(path);
                if (Directory.Exists(path)) queue.Enqueue(Tuple.Create(path, hint.Source, 0));
            } catch { }
        while (queue.Count != 0) {
            if (result.DirectoriesVisited >= maxDirectories || clock.Elapsed > TimeSpan.FromSeconds(6)) {
                result.SearchLimited = true;
                break;
            }
            var entry = queue.Dequeue();
            if (!seen.Add(entry.Item1)) continue;
            try {
                if ((File.GetAttributes(entry.Item1) & FileAttributes.ReparsePoint) != 0) continue;
                result.DirectoriesVisited++;
                foreach (string exe in TargetProcesses.KnownExecutables)
                    add(System.IO.Path.Combine(entry.Item1, exe), entry.Item2);
                if (entry.Item3 >= 5) continue;
                foreach (string child in Directory.EnumerateDirectories(entry.Item1).Take(600)) {
                    string leaf = System.IO.Path.GetFileName(child);
                    if (leaf.StartsWith(".") || leaf.IndexOf("backup", StringComparison.OrdinalIgnoreCase) >= 0 ||
                        leaf.Equals("node_modules", StringComparison.OrdinalIgnoreCase)) continue;
                    if (queue.Count >= maxDirectories) { result.SearchLimited = true; break; }
                    queue.Enqueue(Tuple.Create(child, entry.Item2, entry.Item3 + 1));
                }
            } catch { }
        }
        return result;
    }
}
