using System;
using System.IO;
using System.Linq;
using System.Collections.Generic;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;

public class HostProcess {
    public int Pid;
    public string Executable, Error;
    public bool IsTarget, BlocksTarget;
}

public static class TargetProcesses {
    public static readonly string[] KnownExecutables = {
        "CLIPStudioPaint.exe", "UDMPaintPRO.exe", "UDMPaintEX.exe", "UDMPaint.exe"
    };

    [DllImport("kernel32.dll", SetLastError = true)]
    static extern IntPtr OpenProcess(uint access, bool inherit, int pid);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool QueryFullProcessImageName(IntPtr process, uint flags, StringBuilder name, ref int size);

    [DllImport("kernel32.dll")]
    static extern bool CloseHandle(IntPtr handle);

    public static string ImagePath(Process process) {
        var handle = OpenProcess(0x1000, false, process.Id);
        if (handle == IntPtr.Zero) throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
        try {
            int n = 32768;
            var text = new StringBuilder(n);
            if (!QueryFullProcessImageName(handle, 0, text, ref n))
                throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
            return Path.GetFullPath(text.ToString());
        } finally {
            CloseHandle(handle);
        }
    }

    public static List<HostProcess> Observe(string executable) {
        string selected = executable == null ? null : Engine.NormalizeExecutable(executable);
        string root = selected == null ? null : Path.GetDirectoryName(selected);
        string selectedName = selected == null ? null : Path.GetFileNameWithoutExtension(selected);
        var nameSet = new HashSet<string>(KnownExecutables.Select(Path.GetFileNameWithoutExtension), StringComparer.OrdinalIgnoreCase);
        if (selectedName != null) nameSet.Add(selectedName);
        var seen = new HashSet<int>();
        var result = new List<HostProcess>();
        Process[] allProcesses;
        try { allProcesses = Process.GetProcesses(); } catch { return result; }
        foreach (var process in allProcesses) using (process) {
            string pname;
            try { pname = process.ProcessName; } catch { continue; }
            if (!nameSet.Contains(pname)) continue;
            if (!seen.Add(process.Id)) continue;
            var row = new HostProcess { Pid = process.Id };
            try {
                row.Executable = ImagePath(process);
                row.IsTarget = selected != null && String.Equals(selected, row.Executable, StringComparison.OrdinalIgnoreCase);
                row.BlocksTarget = root != null && String.Equals(root, Path.GetDirectoryName(row.Executable), StringComparison.OrdinalIgnoreCase);
            } catch (Exception e) {
                try { if (process.HasExited) continue; } catch { }
                row.Error = e.Message;
                // A same-name process whose path cannot be inspected must
                // not be treated as safely closed. Other installs are ignored.
                row.BlocksTarget = selectedName != null && String.Equals(pname, selectedName, StringComparison.OrdinalIgnoreCase);
            }
            result.Add(row);
        }
        return result;
    }
}
