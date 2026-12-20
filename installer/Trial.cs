using System;
using System.IO;
using System.Linq;
using System.Collections.Generic;
using System.Diagnostics;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

public class StartupStatus {
    public string build, packageVersion, productVersion, installationId, exe, utc, phase, reason;
    public int pid;
    public ulong creationTime100ns;
}

public sealed class TrialProbeMetrics {
    public int EntriesEnumerated;
    public int MetadataChecked;
    public int FilesRead;
    public int TransientIoErrors;
    public bool UsedLatestIndex;
    public bool UsedRunningPidDirect;
}

public class TrialObservation {
    public bool TargetRunning, DirectoryBusy, TargetExited, MonitorExpired;
    public ulong TargetCreationTime100ns;
    public Dictionary<int, ulong> RunningProcessCreationTimes;
    public string ProbeError;
    public bool ReceiptReadUncertain;
    DateTime? nowUtc;
    public DateTime NowUtc { get { return nowUtc ?? DateTime.UtcNow; } set { nowUtc = value; } }
    public StartupStatus Status;
}

public static class TrialMonitor {
    // Stable receipt protocol identifier (B08: decoupled from PackageIdentity.Version).
    public const string Build = "CSPPlus-ui-trial-20261008";
    const string StartupTimeout = "No successful startup receipt within 15 minutes.";
    static readonly TimeSpan StabilizationWindow = TimeSpan.FromSeconds(10);
    static readonly TimeSpan LaunchDeadline = TimeSpan.FromMinutes(15);
    static readonly TimeSpan MonitorDeadline = TimeSpan.FromHours(2);

#if TEST
    public static Func<string, bool> TestMonitorAliveOverride;
#endif

    [DllImport("kernel32.dll", SetLastError = true), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    static extern IntPtr OpenProcess(uint access, bool inherit, int pid);

    [DllImport("kernel32.dll", SetLastError = true), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    static extern bool GetProcessTimes(IntPtr hProcess, out long creation, out long exit, out long kernel, out long user);

    [DllImport("kernel32.dll"), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    static extern bool CloseHandle(IntPtr handle);

    public static TimeSpan MonitorWindowDuration { get { return MonitorDeadline; } }

    public static DateTime GetMonitorWindowStartUtc(InstallReceipt r) {
        DateTime parsed;
        if (r != null && !String.IsNullOrEmpty(r.MonitorWindowStartUtc) &&
            DateTime.TryParse(r.MonitorWindowStartUtc, null, System.Globalization.DateTimeStyles.RoundtripKind, out parsed)) {
            return parsed.ToUniversalTime();
        }
        return DateTime.Parse(r.InstalledUtc, null, System.Globalization.DateTimeStyles.RoundtripKind).ToUniversalTime();
    }

    static string MonitorMutexKey(string installationId) {
        return "CSPPlus-TrialMonitor-" + Engine.Hash(Encoding.UTF8.GetBytes(installationId ?? ""));
    }

    sealed class MonitorLivenessLock : IDisposable {
        Mutex mutex;
        bool held;
        public MonitorLivenessLock(string installationId) {
            string key = MonitorMutexKey(installationId);
            try {
                bool created;
                mutex = new Mutex(true, "Global\\" + key, out created);
                held = created || mutex.WaitOne(0);
            } catch (AbandonedMutexException) {
                held = true;
            } catch (UnauthorizedAccessException) {
                try {
                    bool created;
                    mutex = new Mutex(true, "Local\\" + key, out created);
                    held = created || mutex.WaitOne(0);
                } catch (AbandonedMutexException) {
                    held = true;
                } catch {
                    if (mutex != null) { mutex.Dispose(); mutex = null; }
                }
            } catch {
                if (mutex != null) { mutex.Dispose(); mutex = null; }
            }
        }
        public void Dispose() {
            if (mutex != null) {
                if (held) { try { mutex.ReleaseMutex(); } catch { } held = false; }
                mutex.Dispose();
                mutex = null;
            }
        }
    }

    // I05: Non-blocking liveness probe for the background TrialMonitor process bound to installationId.
    public static bool IsMonitorAlive(string installationId) {
        if (String.IsNullOrEmpty(installationId)) return false;
#if TEST
        if (TestMonitorAliveOverride != null) return TestMonitorAliveOverride(installationId);
#endif
        string key = MonitorMutexKey(installationId);
        foreach (string prefix in new[] { "Global\\", "Local\\" }) {
            Mutex existing = null;
            try {
                if (!Mutex.TryOpenExisting(prefix + key, out existing) || existing == null) continue;
                bool acquired = false;
                try {
                    acquired = existing.WaitOne(0);
                } catch (AbandonedMutexException) {
                    acquired = true;
                }
                if (acquired) {
                    try { existing.ReleaseMutex(); } catch { }
                    return false;
                }
                return true;
            } catch (UnauthorizedAccessException) {
                // Another privileged session holds the Global monitor mutex -> alive.
                return true;
            } catch {
            } finally {
                if (existing != null) existing.Dispose();
            }
        }
        return false;
    }

    public static ulong TryGetProcessCreationTime100ns(int pid) {
        IntPtr h = OpenProcess(0x1000, false, pid);
        if (h == IntPtr.Zero) return 0;
        try {
            long c, e, k, u;
            return GetProcessTimes(h, out c, out e, out k, out u) && c > 0 ? (ulong)c : 0UL;
        } finally {
            CloseHandle(h);
        }
    }

    static bool StartupTime(StartupStatus status, DateTime now, out DateTime written) {
        written = DateTime.MinValue;
        if (status == null || !DateTime.TryParse(status.utc, null, System.Globalization.DateTimeStyles.RoundtripKind, out written)) return false;
        written = written.ToUniversalTime();
        return written <= now;
    }

    public static string QuoteArgument(string value) {
        var result = new StringBuilder("\"");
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
        Engine.ValidateReceiptObject(root, receipt);
        string path = Engine.Safe(root, Engine.ReceiptName), temp = path + ".m" + Guid.NewGuid().ToString("N").Substring(0, 8);
        try {
            byte[] bytes = new UTF8Encoding(false).GetBytes(Engine.Json.Serialize(receipt));
            using (var stream = new FileStream(temp, FileMode.CreateNew, FileAccess.Write, FileShare.None, 4096, FileOptions.WriteThrough)) {
                stream.Write(bytes, 0, bytes.Length);
                stream.Flush(true);
            }
            if (Engine.ExistingHash(path) != expectedHash || Engine.InstallationIdentity(Engine.ReadReceipt(root)) != expectedId)
                throw new IOException(SetupLang.T("安装代次或记录已改变，旧监测停止写入。", "Installation generation or receipt changed; previous monitor stopped writing."));
            File.Replace(temp, path, null);
        } finally {
            if (File.Exists(temp)) File.Delete(temp);
        }
    }

    static bool IsReadyOrDegraded(string phase) {
        return String.Equals(phase, "ready", StringComparison.Ordinal) ||
               String.Equals(phase, "degraded", StringComparison.Ordinal);
    }

    // B08: Verify runtime receipt package version & installation generation with explicit legacy migration rules.
    static bool MatchesReleaseAndGeneration(StartupStatus s, InstallReceipt r, string expectedInstallationId) {
        if (s == null || r == null) return false;
        string statusVer = !String.IsNullOrEmpty(s.packageVersion) ? s.packageVersion : s.productVersion;
        if (!String.IsNullOrEmpty(r.ProductVersion)) {
            // Modern B08 install receipt: runtime receipt MUST carry matching packageVersion/productVersion.
            if (String.IsNullOrEmpty(statusVer) || !String.Equals(statusVer, r.ProductVersion, StringComparison.Ordinal))
                return false;
        }
        // If runtime receipt includes installationId, it MUST strictly match expectedInstallationId.
        // Legacy receipts lacking installationId are permitted only when productVersion & timestamp match.
        if (!String.IsNullOrEmpty(s.installationId) && !String.IsNullOrEmpty(expectedInstallationId)) {
            if (!String.Equals(s.installationId, expectedInstallationId, StringComparison.OrdinalIgnoreCase))
                return false;
        }
        return true;
    }

    // P05: Match selected receipt PID against its OWN creation time regardless of process enumeration order.
    static bool PidCreationMatches(StartupStatus s, TrialObservation observation) {
        if (s == null || !observation.TargetRunning) return true;
        if (observation.RunningProcessCreationTimes != null && observation.RunningProcessCreationTimes.Count > 0) {
            ulong procCreated;
            if (!observation.RunningProcessCreationTimes.TryGetValue(s.pid, out procCreated)) return false;
            return s.creationTime100ns == 0 || procCreated == 0 || s.creationTime100ns == procCreated;
        }
        return s.creationTime100ns == 0 || observation.TargetCreationTime100ns == 0 ||
               s.creationTime100ns == observation.TargetCreationTime100ns;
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
            if (!r.TrialPending) return r.StartupDegraded ? "verified_degraded" : "verified";

            DateTime installed = DateTime.Parse(r.InstalledUtc, null, System.Globalization.DateTimeStyles.RoundtripKind).ToUniversalTime();
            DateTime windowStart = GetMonitorWindowStartUtc(r);
            var s = observation.Status;
            DateTime written = DateTime.MinValue, now = observation.NowUtc.ToUniversalTime();
            bool pidTimeMatch = PidCreationMatches(s, observation);
            bool versionAndGenMatch = MatchesReleaseAndGeneration(s, r, expectedInstallationId);
            bool fresh = s != null && !String.IsNullOrEmpty(s.exe) && s.build == Build &&
                pidTimeMatch && versionAndGenMatch &&
                String.Equals(Path.GetFullPath(s.exe), Engine.ReceiptExecutable(root, r), StringComparison.OrdinalIgnoreCase) &&
                StartupTime(s, now, out written) && written >= installed;
            if (fresh) report.Fields["startupReceipt"] = s;

            // I10: When receipt probing hit a transient I/O / sharing violation / access error and no valid receipt
            // was readable, NEVER treat the uncertain probe as a crash or trigger rollback — preserve install & retry.
            if (!fresh && s == null && (observation.ReceiptReadUncertain || !String.IsNullOrEmpty(observation.ProbeError))) {
                report.Event("receipt_probe_uncertain_retry", new { error = observation.ProbeError, targetExited = observation.TargetExited });
                if (observation.MonitorExpired || now - windowStart >= MonitorDeadline) {
                    r.TrialState = "expired_unverified";
                    WriteReceipt(root, r, receiptHash, expectedInstallationId);
                    return "expired_unverified";
                }
                return "waiting_receipt_retry";
            }

            // Confirmed explicit failure receipt from loader/core (R01)
            if (fresh && s.phase == "failed") {
                r.TrialFailure = "Plugin startup failed: " + s.reason;
                r.TrialState = "failed";
            }

            bool monitorTimedOut = observation.MonitorExpired || now - windowStart >= MonitorDeadline;
            bool softTimeout = String.Equals(r.TrialFailure, StartupTimeout, StringComparison.Ordinal);
            if ((String.IsNullOrEmpty(r.TrialFailure) || softTimeout) && fresh && IsReadyOrDegraded(s.phase)) {
                if (observation.TargetRunning) {
                    TimeSpan elapsed = now - written;
                    if (elapsed < StabilizationWindow) {
                        report.Fields["stabilizationRemainingSec"] = Math.Max(0.0, Math.Round((StabilizationWindow - elapsed).TotalSeconds, 1));
                        return "waiting";
                    }
                    if (softTimeout) report.Event("startup_timeout_recovered", r.TrialFailure);
                    r.TrialFailure = null;
                    r.TrialPending = false;
                    r.StartupDegraded = String.Equals(s.phase, "degraded", StringComparison.Ordinal);
                    r.LastObservedPhase = s.phase;
                    r.LastObservedUtc = s.utc;
                    r.VerifiedPid = s.pid;
                    r.VerifiedCreationTime100ns = s.creationTime100ns;
                    r.TrialState = r.StartupDegraded ? "verified_degraded" : "verified";
                    WriteReceipt(root, r, receiptHash, expectedInstallationId);
                    report.Event("startup_verified", new { status = s, degraded = r.StartupDegraded, verifiedPid = s.pid, creationTime100ns = s.creationTime100ns });
                    return r.TrialState;
                }

                // I04: A fresh, trusted ready/degraded receipt is ITSELF proof that the host started cleanly,
                // even if the entire launch + clean exit occurred between two monitor polls (TargetExited == false).
                if (monitorTimedOut) {
                    r.TrialFailure = null;
                    r.LastObservedPhase = s.phase;
                    r.LastObservedUtc = s.utc;
                    r.TrialState = "expired_unverified";
                    WriteReceipt(root, r, receiptHash, expectedInstallationId);
                    report.Event("trial_monitor_expired_unverified", new { targetRunning = false, lastPhase = r.LastObservedPhase });
                    return "expired_unverified";
                }
                if (r.TrialState != "exited_early_retry" || r.LastObservedUtc != s.utc || r.LastObservedPhase != s.phase) {
                    r.TrialFailure = null;
                    r.LastObservedPhase = s.phase;
                    r.LastObservedUtc = s.utc;
                    r.TrialState = "exited_early_retry";
                    WriteReceipt(root, r, receiptHash, expectedInstallationId);
                    report.Event("early_exit_after_ready_allowed_retry", new {
                        phase = s.phase,
                        utc = s.utc,
                        observedRunningBeforeExit = observation.TargetExited,
                        elapsedSec = (now - written).TotalSeconds
                    });
                }
                return "exited_early_retry";
            }

            // Genuine crash/abort before any ready/degraded receipt was ever emitted
            if (String.IsNullOrEmpty(r.TrialFailure) && observation.TargetExited) {
                if (!IsReadyOrDegraded(r.LastObservedPhase)) {
                    r.TrialFailure = "Selected program exited before initialization completed.";
                    r.TrialState = "failed";
                } else if (!monitorTimedOut) {
                    return "exited_early_retry";
                }
            }

            // I05: Explicit terminal state when 2-hour monitor deadline expires while host is running or saw ready/early-exit
            if (String.IsNullOrEmpty(r.TrialFailure) && monitorTimedOut) {
                if (observation.TargetRunning || IsReadyOrDegraded(r.LastObservedPhase)) {
                    r.TrialState = "expired_unverified";
                    WriteReceipt(root, r, receiptHash, expectedInstallationId);
                    report.Event("trial_monitor_expired_unverified", new { targetRunning = observation.TargetRunning, lastPhase = r.LastObservedPhase });
                    return "expired_unverified";
                }
            }

            if (observation.TargetRunning && (String.IsNullOrEmpty(r.TrialFailure) || softTimeout) && (softTimeout || now - windowStart > LaunchDeadline))
                return "waiting_for_startup";
            if (String.IsNullOrEmpty(r.TrialFailure) && !observation.TargetRunning && !IsReadyOrDegraded(r.LastObservedPhase) && now - windowStart > LaunchDeadline) {
                r.TrialFailure = StartupTimeout;
                r.TrialState = "timeout";
            }
            if (String.IsNullOrEmpty(r.TrialFailure)) return "waiting";

            report.Fields["trialFailure"] = r.TrialFailure;
            report.Fields["trialReceipt"] = r;
            WriteReceipt(root, r, receiptHash, expectedInstallationId);
            if (observation.DirectoryBusy) return "waiting_for_exit";

            string hostBackup = Engine.Safe(Engine.Safe(root, r.Backup), String.IsNullOrEmpty(r.HostBackupSlot) ? Engine.ExecutableName(r) : r.HostBackupSlot);
            if (r.OriginalExecutableHash != null && Engine.HashFile(hostBackup) != r.OriginalExecutableHash)
                throw new Exception(SetupLang.T("主程序备份校验失败，保留现场供人工恢复。", "Host executable backup verification failed; current files were left intact for manual recovery."));
            report.Event("trial_failed", r.TrialFailure);
            Diagnostics.RuntimeLogs(Engine.ReceiptExecutable(root, r), report);
            // I01: On upgrade failure, restore the PREVIOUS working version; on fresh install, cleanly uninstall.
            Engine.RollbackTrialOrUninstall(root, report, closed, expectedInstallationId);
            return "rolled_back";
        }
    }

    enum ReceiptReadOutcome {
        Absent,
        Valid,
        InvalidOrMismatch,
        TransientIoError
    }

    // I10: Explicitly distinguish absent, corrupt/mismatched JSON, transient I/O / sharing violation, and valid receipt.
    static ReceiptReadOutcome TryReadReceiptFile(string file, string exe, DateTime nowUtc, Dictionary<int, ulong> runningPids, bool targetRunning,
                                                 out StartupStatus statusOut, out string ioErrorOut) {
        statusOut = null;
        ioErrorOut = null;
        try {
            using (var stream = new FileStream(file, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete)) {
                if (stream.Length <= 0 || stream.Length > 16384) return ReceiptReadOutcome.InvalidOrMismatch;
                using (var reader = new StreamReader(stream, Encoding.UTF8, true)) {
                    string raw = reader.ReadToEnd();
                    var status = Engine.Json.Deserialize<StartupStatus>(raw);
                    DateTime statusUtc;
                    if (status == null || status.build != Build || String.IsNullOrEmpty(status.exe))
                        return ReceiptReadOutcome.InvalidOrMismatch;
                    if (!StartupTime(status, nowUtc, out statusUtc))
                        return ReceiptReadOutcome.InvalidOrMismatch;
                    if (!String.Equals(Path.GetFullPath(status.exe), exe, StringComparison.OrdinalIgnoreCase))
                        return ReceiptReadOutcome.InvalidOrMismatch;
                    if (targetRunning && runningPids != null) {
                        ulong procCreated;
                        if (!runningPids.TryGetValue(status.pid, out procCreated))
                            return ReceiptReadOutcome.InvalidOrMismatch;
                        if (status.creationTime100ns != 0 && procCreated != 0 && status.creationTime100ns != procCreated)
                            return ReceiptReadOutcome.InvalidOrMismatch;
                    }
                    statusOut = status;
                    return ReceiptReadOutcome.Valid;
                }
            }
        } catch (FileNotFoundException) {
            return ReceiptReadOutcome.Absent;
        } catch (DirectoryNotFoundException) {
            return ReceiptReadOutcome.Absent;
        } catch (IOException ex) {
            ioErrorOut = "IOException: " + ex.Message;
            return ReceiptReadOutcome.TransientIoError;
        } catch (UnauthorizedAccessException ex) {
            ioErrorOut = "UnauthorizedAccessException: " + ex.Message;
            return ReceiptReadOutcome.TransientIoError;
        } catch {
            return ReceiptReadOutcome.InvalidOrMismatch;
        }
    }

    // P05 + I10: O(1) PID-targeted lookup while host runs, O(1) latest.json + seen-PID fast path when exited,
    // and WIN32_FIND_DATA-cached bounded fallback with separate metrics and explicit transient I/O reporting.
    public static StartupStatus ProbeRuntimeStatus(string runtimeDir, string exe, DateTime installedUtc, DateTime nowUtc,
        Dictionary<int, ulong> runningPids, bool targetRunning, out int filesProbed, out string probeError) {
        TrialProbeMetrics metrics;
        return ProbeRuntimeStatus(runtimeDir, exe, installedUtc, nowUtc, runningPids, targetRunning, null, out filesProbed, out probeError, out metrics);
    }

    public static StartupStatus ProbeRuntimeStatus(string runtimeDir, string exe, DateTime installedUtc, DateTime nowUtc,
        Dictionary<int, ulong> runningPids, bool targetRunning, IEnumerable<int> recentlySeenPids,
        out int filesProbed, out string probeError, out TrialProbeMetrics metrics) {
        int localProbed = 0;
        string localProbeError = null;
        var localMetrics = new TrialProbeMetrics();
        StartupStatus best = null;
        DateTime bestUtc = DateTime.MinValue;
        string firstIoError = null;

        Action<string, bool> tryCandidate = (candidatePath, requireRunningMatch) => {
            localProbed++;
            localMetrics.FilesRead++;
            StartupStatus st;
            string ioErr;
            var outcome = TryReadReceiptFile(candidatePath, exe, nowUtc, runningPids, requireRunningMatch, out st, out ioErr);
            if (outcome == ReceiptReadOutcome.TransientIoError) {
                localMetrics.TransientIoErrors++;
                if (firstIoError == null) firstIoError = ioErr;
                return;
            }
            DateTime stUtc;
            if (outcome == ReceiptReadOutcome.Valid && st != null && StartupTime(st, nowUtc, out stUtc) && (best == null || stUtc > bestUtc)) {
                best = st;
                bestUtc = stUtc;
            }
        };

        try {
            if (!Directory.Exists(runtimeDir)) {
                filesProbed = localProbed;
                probeError = localProbeError;
                metrics = localMetrics;
                return null;
            }

            if (targetRunning && runningPids != null && runningPids.Count > 0) {
                localMetrics.UsedRunningPidDirect = true;
                foreach (int pid in runningPids.Keys) {
                    tryCandidate(Path.Combine(runtimeDir, "runtime-" + pid + ".json"), true);
                }
                if (best == null && firstIoError != null) localProbeError = firstIoError;
                filesProbed = localProbed;
                probeError = localProbeError;
                metrics = localMetrics;
                return best;
            }

            // Host not currently running:
            // Fast path 1: check previously observed PIDs for this host directly in O(1).
            var checkedPaths = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            if (recentlySeenPids != null) {
                foreach (int pid in recentlySeenPids) {
                    string p = Path.Combine(runtimeDir, "runtime-" + pid + ".json");
                    if (checkedPaths.Add(p)) tryCandidate(p, false);
                }
            }

            // Fast path 2: check O(1) incremental latest.json written by AA_CSPPlusLoader.dll.
            string latestPath = Path.Combine(runtimeDir, "latest.json");
            if (File.Exists(latestPath)) {
                localMetrics.UsedLatestIndex = true;
                StartupStatus latestSt;
                string latestErr;
                localMetrics.FilesRead++;
                localProbed++;
                var latestOutcome = TryReadReceiptFile(latestPath, exe, nowUtc, runningPids, false, out latestSt, out latestErr);
                if (latestOutcome == ReceiptReadOutcome.TransientIoError) {
                    localMetrics.TransientIoErrors++;
                    if (firstIoError == null) firstIoError = latestErr;
                } else if (latestOutcome == ReceiptReadOutcome.Valid && latestSt != null) {
                    DateTime latestUtc;
                    if (StartupTime(latestSt, nowUtc, out latestUtc) && latestUtc >= installedUtc && (best == null || latestUtc > bestUtc)) {
                        best = latestSt;
                        bestUtc = latestUtc;
                        filesProbed = localProbed;
                        probeError = localProbeError;
                        metrics = localMetrics;
                        return best;
                    }
                }
            }

            if (best != null) {
                filesProbed = localProbed;
                probeError = localProbeError;
                metrics = localMetrics;
                return best;
            }

            // Bounded fallback scan using DirectoryInfo.EnumerateFiles (WIN32_FIND_DATA carries Length + LastWriteTimeUtc
            // without issuing extra per-file GetFileAttributesEx syscalls). Maintain a fixed top-64 list in-place.
            DateTime cutoff = installedUtc.AddMinutes(-1);
            const int MaxCandidates = 64;
            var top = new List<KeyValuePair<DateTime, string>>(MaxCandidates + 1);
            var dirInfo = new DirectoryInfo(runtimeDir);
            foreach (FileInfo fi in dirInfo.EnumerateFiles("runtime-*.json")) {
                localMetrics.EntriesEnumerated++;
                long len;
                DateTime mtime;
                try {
                    len = fi.Length;
                    mtime = fi.LastWriteTimeUtc;
                    localMetrics.MetadataChecked++;
                } catch (IOException ex) {
                    localMetrics.TransientIoErrors++;
                    if (firstIoError == null) firstIoError = ex.Message;
                    continue;
                } catch (UnauthorizedAccessException ex) {
                    localMetrics.TransientIoErrors++;
                    if (firstIoError == null) firstIoError = ex.Message;
                    continue;
                } catch {
                    continue;
                }
                if (len < 24 || len > 16384 || mtime < cutoff) continue;
                string full = fi.FullName;
                if (checkedPaths.Contains(full)) continue;
                if (top.Count < MaxCandidates || mtime > top[top.Count - 1].Key) {
                    int pos = top.Count;
                    while (pos > 0 && top[pos - 1].Key < mtime) pos--;
                    top.Insert(pos, new KeyValuePair<DateTime, string>(mtime, full));
                    if (top.Count > MaxCandidates) top.RemoveAt(MaxCandidates);
                }
            }
            foreach (var item in top) {
                tryCandidate(item.Value, false);
            }
        } catch (Exception ex) {
            localMetrics.TransientIoErrors++;
            if (firstIoError == null) firstIoError = ex.Message;
        }
        if (best == null && firstIoError != null) localProbeError = firstIoError;
        filesProbed = localProbed;
        probeError = localProbeError;
        metrics = localMetrics;
        return best;
    }

    public static int CleanupStaleReceipts(string runtimeDir, DateTime nowUtc, int maxDelete = 100) {
        int deleted = 0;
        try {
            if (!Directory.Exists(runtimeDir)) return 0;
            DateTime staleCutoff = nowUtc.AddDays(-7);
            var dirInfo = new DirectoryInfo(runtimeDir);
            foreach (FileInfo fi in dirInfo.EnumerateFiles("runtime-*.json").Take(2000)) {
                if (deleted >= maxDelete) break;
                try {
                    if (fi.LastWriteTimeUtc > staleCutoff || fi.Length > 16384) continue;
                    var st = Engine.Json.Deserialize<StartupStatus>(File.ReadAllText(fi.FullName));
                    if (st == null || st.build == null || !st.build.StartsWith("CSPPlus-ui-trial-", StringComparison.Ordinal)) continue;
                    File.Delete(fi.FullName);
                    deleted++;
                } catch { }
            }
        } catch { }
        return deleted;
    }

    public static StartupStatus ProbeRuntimeDirs(
        IEnumerable<string> runtimeDirs, string exe, DateTime installedUtc, DateTime nowUtc,
        Dictionary<int, ulong> runningPids, bool targetRunning, HashSet<int> seenPids,
        out int totalProbed, out string probeError, out TrialProbeMetrics combinedMetrics) {
        int accProbed = 0;
        string firstErr = null;
        var accMetrics = new TrialProbeMetrics();
        StartupStatus best = null;
        DateTime bestWritten = DateTime.MinValue;
        var visited = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (string dir in runtimeDirs ?? Enumerable.Empty<string>()) {
            if (String.IsNullOrWhiteSpace(dir) || !visited.Add(dir)) continue;
            int p;
            string err;
            TrialProbeMetrics m;
            StartupStatus st = ProbeRuntimeStatus(dir, exe, installedUtc, nowUtc, runningPids, targetRunning, seenPids, out p, out err, out m);
            accProbed += p;
            if (m != null) {
                accMetrics.EntriesEnumerated += m.EntriesEnumerated;
                accMetrics.MetadataChecked += m.MetadataChecked;
                accMetrics.FilesRead += m.FilesRead;
                accMetrics.TransientIoErrors += m.TransientIoErrors;
                accMetrics.UsedLatestIndex |= m.UsedLatestIndex;
                accMetrics.UsedRunningPidDirect |= m.UsedRunningPidDirect;
            }
            if (st != null) {
                DateTime w;
                if (!DateTime.TryParse(st.utc, null, System.Globalization.DateTimeStyles.RoundtripKind, out w)) w = DateTime.MinValue;
                else w = w.ToUniversalTime();
                if (best == null || w >= bestWritten) {
                    best = st;
                    bestWritten = w;
                }
            } else if (err != null && firstErr == null) {
                firstErr = err;
            }
        }
        totalProbed = accProbed;
        probeError = best == null ? firstErr : null;
        combinedMetrics = accMetrics;
        return best;
    }

    public static int Run(string root, string installReport, string expectedInstallationId) {
        Report report = null;
        try {
            Engine.LoadPayload();
            if (String.IsNullOrEmpty(expectedInstallationId)) throw new ArgumentException("Installation identity missing.");
            var initialReceipt = Engine.ReadReceipt(root);
            string exe = Engine.ReceiptExecutable(root, initialReceipt);
            DateTime installedUtc = DateTime.Parse(initialReceipt.InstalledUtc, null, System.Globalization.DateTimeStyles.RoundtripKind).ToUniversalTime();
            DateTime windowStartUtc = GetMonitorWindowStartUtc(initialReceipt);
            report = new Report("trial-monitor", exe, Path.GetDirectoryName(installReport));
            report.Fields["installationReport"] = installReport;
            report.Fields["installationId"] = expectedInstallationId;

            var runtimeDirs = new List<string>();
            string primaryRuntime = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "CSPPlus", "runtime");
            runtimeDirs.Add(primaryRuntime);

            // S08: Record monitor token identity and, under cross-account UAC elevation,
            // also monitor the interactive desktop shell user's %LOCALAPPDATA%\CSPPlus\runtime.
            TokenIdentityInfo curToken = HostLauncher.InspectCurrentProcessToken();
            report.Fields["monitorIntegrityRid"] = String.Format("0x{0:X}", curToken.IntegrityRid);
            report.Fields["monitorSessionId"] = curToken.SessionId;
            report.Fields["monitorElevated"] = curToken.IsElevated;
            string shellRuntimeDir;
            TokenIdentityInfo shellIdentity;
            if (HostLauncher.TryResolveDesktopShellRuntimeDir(out shellRuntimeDir, out shellIdentity) &&
                !String.IsNullOrWhiteSpace(shellRuntimeDir) &&
                !String.Equals(shellRuntimeDir, primaryRuntime, StringComparison.OrdinalIgnoreCase)) {
                runtimeDirs.Add(shellRuntimeDir);
                report.Fields["crossAccountShellRuntimeMonitored"] = true;
                if (shellIdentity != null)
                    report.Fields["desktopShellIntegrityRid"] = String.Format("0x{0:X}", shellIdentity.IntegrityRid);
            }
            foreach (string rd in runtimeDirs) CleanupStaleReceipts(rd, DateTime.UtcNow, 100);

            using (new MonitorLivenessLock(expectedInstallationId)) {
                bool seen = false;
                var seenPids = new HashSet<int>();
                string last = "";
                int consecutiveProbeErrors = 0;
                DateTime deadline = windowStartUtc.Add(MonitorDeadline);
                while (DateTime.UtcNow < deadline) {
                    if (!File.Exists(Engine.Safe(root, Engine.ReceiptName))) {
                        report.Finish(false, SetupLang.T("安装记录已移除；停止验证。", "Installation receipt was removed; verification stopped."));
                        return 1;
                    }
                    var o = new TrialObservation();
                    var runningPids = new Dictionary<int, ulong>();
                    foreach (var process in TargetProcesses.Observe(exe)) {
                        o.DirectoryBusy |= process.BlocksTarget;
                        if (process.IsTarget) {
                            o.TargetRunning = true;
                            ulong ctime = TryGetProcessCreationTime100ns(process.Pid);
                            runningPids[process.Pid] = ctime;
                            seenPids.Add(process.Pid);
                        }
                    }
                    o.RunningProcessCreationTimes = runningPids;
                    o.TargetExited = seen && !o.TargetRunning;
                    seen |= o.TargetRunning;

                    int probed;
                    string probeErr;
                    TrialProbeMetrics probeMetrics;
                    o.Status = ProbeRuntimeDirs(runtimeDirs, exe, installedUtc, o.NowUtc, runningPids, o.TargetRunning, seenPids, out probed, out probeErr, out probeMetrics);
                    // P05: Bind TargetCreationTime100ns strictly to the SELECTED receipt's PID!
                    if (o.Status != null && runningPids.ContainsKey(o.Status.pid)) {
                        o.TargetCreationTime100ns = runningPids[o.Status.pid];
                    } else if (runningPids.Count == 1) {
                        o.TargetCreationTime100ns = runningPids.Values.First();
                    }
                    o.ProbeError = probeErr;
                    o.ReceiptReadUncertain = !String.IsNullOrEmpty(probeErr);
                    if (probeErr != null) {
                        consecutiveProbeErrors++;
                        if (consecutiveProbeErrors <= 3 || consecutiveProbeErrors % 30 == 0)
                            report.Event("runtime_dir_probe_error", new { count = consecutiveProbeErrors, error = probeErr });
                    } else {
                        consecutiveProbeErrors = 0;
                    }

                    string state;
                    try { state = Step(root, report, o, () => Engine.Closed(exe), expectedInstallationId); }
                    catch (TimeoutException) { Thread.Sleep(2000); continue; }
                    report.Fields["trialState"] = state;
                    if (state != last) {
                        report.Event("trial_state", state);
                        last = state;
                        if (state == "waiting_for_exit") report.Finish(false, SetupLang.T("试装失败，等待目标程序退出后自动回滚。不会强制结束进程。", "Trial startup failed; waiting for the host application to close before rolling back automatically."));
                        if (state == "waiting_for_recovery") report.Finish(false, SetupLang.T("发现未完成安装事务，暂不更新验证状态。请退出程序后重新运行安装或卸载恢复。", "An unfinished installation transaction was found; close the host application and run Install or Uninstall to recover."));
                        if (state == "exited_early_retry") report.Event("early_exit_recorded", "Will resume verification on next launch.");
                        if (state == "waiting_receipt_retry") report.Event("receipt_retry_waiting", probeErr ?? "transient_io");
                    }
                    if (state == "verified") { report.Finish(true, SetupLang.T("本次初始化通过；实际画面与全部功能仍需验证。", "Startup initialization verified.")); return 0; }
                    if (state == "verified_degraded") { report.Finish(true, SetupLang.T("核心初始化通过，部分可选模块已降级运行；请核对日志与功能。", "Core startup verified with optional module degradation; review logs and functionality.")); return 0; }
                    if (state == "superseded") { report.Finish(true, SetupLang.T("安装已移除或代次改变，旧监测已停止，不更改当前安装。", "Installation removed or superseded; previous monitor stopped.")); return 0; }
                    if (state == "rolled_back") { report.Finish(false, SetupLang.T("试装失败，已自动恢复升级/安装前状态。原备份保留。", "Trial startup failed; automatically restored pre-install/pre-upgrade state. Backups were preserved.")); return 1; }
                    if (state == "expired_unverified") { report.Finish(false, SetupLang.T("2 小时监测窗口已到期且未收到启动回执，已标记为未验证待确认状态；可重新打开安装器恢复监测、保留或还原。", "2-hour monitor window elapsed without a startup receipt; marked as expired_unverified. Re-open the installer to resume monitoring, keep, or restore.")); return 1; }
                    Thread.Sleep(2000);
                }

                // Monitor loop deadline reached — record explicit expired_unverified terminal state (I05)
                try {
                    var finalObs = new TrialObservation { MonitorExpired = true };
                    foreach (var process in TargetProcesses.Observe(exe)) {
                        finalObs.DirectoryBusy |= process.BlocksTarget;
                        if (process.IsTarget) finalObs.TargetRunning = true;
                    }
                    string finalState = Step(root, report, finalObs, () => Engine.Closed(exe), expectedInstallationId);
                    report.Fields["trialState"] = finalState;
                } catch (Exception ex) {
                    report.Event("monitor_expiry_finalize_error", ex.Message);
                }
                report.Finish(false, SetupLang.T("验证或恢复尚未完成，已记录到期未验证状态。请退出程序后重新打开安装器恢复监测、保留或还原。", "Verification did not complete within the monitoring window and was marked expired_unverified. Close the host application and re-open the installer to resume monitoring, keep, or restore."));
                return 1;
            }
        } catch (Exception e) {
            if (report != null) { report.Event("monitor_error", e.ToString()); try { report.Finish(false, e.Message); } catch { } }
            return 2;
        }
    }
}
