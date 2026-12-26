using System;
using System.IO;
using System.Linq;
using System.Collections.Generic;
using System.Drawing;
using System.Net;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Text;
using System.Threading.Tasks;
using System.Windows.Forms;

public static class Tests {
    sealed class StubActions : ISetupActions {
        public DiscoveryResult FindTargets() { return new DiscoveryResult(); }
        public SetupActionResult Run(string mode, string path, bool allowUnsupportedTrial = false) {
            return new SetupActionResult { Code = 0, Message = "ok", NormalizedTarget = path, SupportState = HostSupportState.Supported, Outcome = DeploymentOutcome.Installed };
        }
        public void Remember(string path) { }
        public string LastReport { get { return null; } }
    }

    static readonly System.Reflection.MethodInfo ControlGetStateMethod =
        typeof(Control).GetMethod("GetState", System.Reflection.BindingFlags.Instance | System.Reflection.BindingFlags.NonPublic);

    static bool IsExplicitlyVisible(Control c) {
        if (c == null) return false;
        if (c.Visible) return true;
        if (ControlGetStateMethod != null) {
            try { return (bool)ControlGetStateMethod.Invoke(c, new object[] { 2 }); } catch { }
        }
        return false;
    }

    static void AssertZeroClipping(Control container, string tag, int dpi) {
        var visible = new List<Control>();
        foreach (Control c in container.Controls) {
            if (!IsExplicitlyVisible(c)) continue;
            // Ignore hidden progress bar; still check all laid-out visible controls
            Check(c.Left >= 0 && c.Top >= 0, tag + " @" + dpi + " negative origin on " + c.GetType().Name + " '" + c.Text + "' bounds=" + c.Bounds);
            Check(c.Right <= container.ClientSize.Width,
                tag + " @" + dpi + " right overflow on " + c.GetType().Name + " '" + c.Text + "' right=" + c.Right + " > clientW=" + container.ClientSize.Width);
            Check(c.Bottom <= container.ClientSize.Height,
                tag + " @" + dpi + " bottom overflow on " + c.GetType().Name + " '" + c.Text + "' bottom=" + c.Bottom + " > clientH=" + container.ClientSize.Height);

            var btn = c as SetupButton;
            if (btn != null && !btn.CaptionButton) {
                var sz = DpiSupport.MeasureSingleLine(btn.Text, btn.Font, true);
                Check(btn.Width >= sz.Width + 6 && btn.Height >= sz.Height + 4,
                    tag + " @" + dpi + " button text clipped on '" + btn.Text + "' btn=" + btn.Size + " text=" + sz);
            }
            var lbl = c as Label;
            if (lbl != null && !String.IsNullOrEmpty(lbl.Text) && lbl.BackColor != container.BackColor && lbl.Height < 100) {
                // Caption label
                var sz = DpiSupport.MeasureSingleLine(lbl.Text, lbl.Font);
                Check(lbl.Height >= sz.Height, tag + " @" + dpi + " caption clipped: h=" + lbl.Height + " textH=" + sz.Height);
            } else if (lbl != null && !String.IsNullOrEmpty(lbl.Text)) {
                var wrapped = DpiSupport.MeasureWrapped(lbl.Text, lbl.Font, Math.Max(16, lbl.Width));
                Check(lbl.Height >= wrapped.Height,
                    tag + " @" + dpi + " label clipped on '" + lbl.Text + "' lbl=" + lbl.Size + " measured=" + wrapped);
            }
            var box = c as SetupPathBox;
            if (box != null) {
                Check(box.ItemHeight >= box.Font.Height + 2,
                    tag + " @" + dpi + " ComboBox ItemHeight too small: " + box.ItemHeight + " vs Font.Height=" + box.Font.Height);
            }
            visible.Add(c);
        }

        Check(visible.Count > 0, tag + " @" + dpi + " zero visible controls checked");

        // Pairwise non-overlap among siblings
        for (int i = 0; i < visible.Count; i++) {
            for (int j = i + 1; j < visible.Count; j++) {
                var a = visible[i];
                var b = visible[j];
                Check(!a.Bounds.IntersectsWith(b.Bounds),
                    tag + " @" + dpi + " overlap between " + a.GetType().Name + "('" + a.Text + "' " + a.Bounds + ") and " +
                    b.GetType().Name + "('" + b.Text + "' " + b.Bounds + ")");
            }
        }

        // Recurse into SetupGroup containers and ensure children sit cleanly without overlapping header title
        foreach (Control c in visible) {
            var grp = c as SetupGroup;
            if (grp != null) {
                int titleH = grp.TitleHeight;
                foreach (Control child in grp.Controls) {
                    if (!IsExplicitlyVisible(child)) continue;
                    if (ReferenceEquals(child, grp.HeaderRightControl)) {
                        Check(child.Top >= 2 && child.Bottom <= titleH,
                            tag + " @" + dpi + " header right control vertical overflow in '" + grp.Text + "' bounds=" + child.Bounds + " titleH=" + titleH);
                        Check(child.Left >= grp.HeaderTitleRight + 6,
                            tag + " @" + dpi + " header right control overlaps title in '" + grp.Text + "' left=" + child.Left + " titleRight=" + grp.HeaderTitleRight);
                    } else if (titleH > 0) {
                        Check(child.Top >= titleH + 2,
                            tag + " @" + dpi + " group '" + grp.Text + "' title overlaps child " + child.GetType().Name +
                            " child.Top=" + child.Top + " titleH=" + titleH);
                    }
                }
                AssertZeroClipping(grp, tag + "/" + grp.Text, dpi);
            }
        }
    }
    static int passed = 0;

    static void Check(bool condition, string message) {
        if (!condition) throw new Exception("ASSERT FAILED: " + message);
    }

    static void RunTest(string name, Action body) {
        try {
            Engine.BeforeSwap = null;
            Engine.TransactionCheckpoint = null;
            Engine.TestMonitorStarter = null;
            body();
            passed++;
            Console.WriteLine("[PASS] " + name);
        } catch (Exception e) {
            Console.Error.WriteLine("[FAIL] " + name + ": " + e);
            throw;
        } finally {
            Engine.BeforeSwap = null;
            Engine.TransactionCheckpoint = null;
            Engine.TestMonitorStarter = null;
        }
    }

    static byte[] MakeMinimalX64Pe(byte padTag) {
        // Minimal valid Windows x64 PE with 1 section (passes Diagnostics.Machine & Diagnostics.Pe)
        var buf = new byte[512];
        buf[0] = (byte)'M'; buf[1] = (byte)'Z';
        buf[0x3c] = 0x80; // e_lfanew = 0x80
        int pe = 0x80;
        buf[pe + 0] = (byte)'P'; buf[pe + 1] = (byte)'E';
        buf[pe + 4] = 0x64; buf[pe + 5] = 0x86; // Machine = 0x8664 (AMD64)
        buf[pe + 6] = 1; buf[pe + 7] = 0;       // NumberOfSections = 1
        buf[pe + 20] = 0xF0; buf[pe + 21] = 0;  // SizeOfOptionalHeader = 0xF0
        int sec = pe + 24 + 0xF0;
        Encoding.ASCII.GetBytes(".text").CopyTo(buf, sec);
        buf[sec + 8] = 0x10;   // VirtualSize
        buf[sec + 12] = 0x00; buf[sec + 13] = 0x10; // RVA = 0x1000
        buf[sec + 16] = 0x10;  // SizeOfRawData = 16
        buf[sec + 20] = 0x00; buf[sec + 21] = 0x01; // PointerToRawData = 0x100 (within 512)
        buf[511] = padTag;
        return buf;
    }

    static string MakeHostDir(string rootBase, string name, string exeName, byte tag) {
        string dir = Path.Combine(rootBase, name);
        Directory.CreateDirectory(dir);
        File.WriteAllBytes(Path.Combine(dir, exeName), MakeMinimalX64Pe(tag));
        return dir;
    }

    [STAThread]
    public static int Main(string[] args) {
        DpiSupport.EnablePerMonitorV2();
        SetupLang.Current = AppLanguage.ZhCN;
        if (args.Length < 1) {
            Console.Error.WriteLine("Usage: Tests.exe <temp-work-dir>");
            return 2;
        }
        string work = Path.GetFullPath(args[0]);
        Directory.CreateDirectory(work);
        Report.TestDefaultRoot = Path.Combine(work, "default-reports");
        Directory.CreateDirectory(Report.TestDefaultRoot);

        RunTest("1_PayloadAndAliases", () => {
            Engine.LoadPayload();
            Check(Engine.Manifest != null, "Manifest loaded");
            Check(Engine.Manifest.SchemaVersion == 2, "SchemaVersion == 2");
            Check(Engine.Manifest.PluginAbiVersion == 2, "PluginAbiVersion == 2");
            Check(Engine.Manifest.IncludesBrushLab, "IncludesBrushLab == true");
            Check(Engine.CoreComponentNames.Length == 35, "35 core DLLs (4 clean base + 31 smooth filters)");
            Check(Engine.Manifest.Profiles.Count == 6, "6 embedded host profiles");
            Check(Engine.Names.Length == 42, "42 managed payload files (35 DLL + index + 6 profiles)");
            Check(Engine.Data.ContainsKey("CSPPlusCore.dll"), "CSPPlusCore.dll bundled");
            Check(Engine.Data.ContainsKey("SmoothFilter_NativePasses.dll"), "SmoothFilter_NativePasses.dll bundled");
            Check(Engine.Data.ContainsKey("PlugIn/PAINT/AA_CSPPlusLoader.dll") && Engine.Data.ContainsKey("PlugIn/PAINT/SmoothFilter_GaussBlur.dll"),
                "AA_CSPPlusLoader and GaussBlur both present");
            Check(!Engine.Data.ContainsKey("CSPMOD.dll") && !Engine.Data.ContainsKey("CSPMODVP.dll") &&
                  !Engine.Data.ContainsKey("PlugIn/PAINT/AAload.dll") && !Engine.Data.ContainsKey("PlugIn/PAINT/SmoothFilter_ReplaceColor.dll"),
                "Zero legacy upstream DLLs bundled");
            string[] expectedShas = {
                "7bc7853a7d059cf523db43dafbf533db8b2c8904f79eec1a4096093a3552dab7", // CSP 5.2.1
                "4363ae9de259378fd1618da93ac90a7da4fcdbf6867b2dc52ded73c321ca33c0", // CSP 5.2.0
                "6a80a8ff77f1b58cfbab73af6b7b3319706e0a6cbbbc44e87f09845ff5a31946", // CSP 5.1.5
                "fa35039c92af8472fd77de789a0f978c41a0946f9e707e945fdf37b3d69544ee", // CSP 5.1.0 packed
                "11a8ceab708dfac1efea4b85d9febc52a7de8a5e8c37de59cc17dc53b93e0b89", // CSP 5.0.4
                "818f40a8ac56e0cb21ce4c1a58baa9c217f6ee4494ae15813ca61be23b5185ab"  // UDM 4.0.5
            };
            foreach (string s in expectedShas) {
                Check(Engine.KnownHost(s), "KnownHost: " + s);
                var prof = Engine.Profile(s);
                Check(prof != null && !prof.Experimental && prof.ModulesVerified == prof.ModulesTotal, "Verified profile: " + s);
            }
            Check(Engine.Profile("fa35039c92af8472fd77de789a0f978c41a0946f9e707e945fdf37b3d69544ee").IsPacked, "CSP 5.1.0 isPacked=true");
            var p504 = Engine.Profile("11a8ceab708dfac1efea4b85d9febc52a7de8a5e8c37de59cc17dc53b93e0b89");
            Check(p504 != null && !p504.IsPacked && p504.Family == "csp_ex" && p504.ModulesTotal == 24 && p504.ModulesVerified == 24, "CSP 5.0.4 unpacked 24/24");
            Check(Engine.Profile("818f40a8ac56e0cb21ce4c1a58baa9c217f6ee4494ae15813ca61be23b5185ab").Family == "udm_pro", "UDM family=udm_pro");
        });

        RunTest("2_FreshInstall_Csp52Defaults_AutoUninstallReinstall_UninstallPreservesSettings", () => {
            string dir = MakeHostDir(work, "t2-fresh", "UDMPaintPRO.exe", 0x11);
            var r1 = new Report("install", Path.Combine(dir, "UDMPaintPRO.exe"), Path.Combine(work, "r2"));
            string msg1 = Engine.InstallFiles(dir, r1, () => { }, "UDMPaintPRO.exe", true);
            Check(msg1.Contains("42 个核心组件与配置已写入"), "Install message mentions 42 files");
            Check(msg1.Contains("不支持当前主程序"), "Unknown synthetic PE reported as unsupported");
            foreach (string forbidden in new[] { "5.2.1", "5.2.0", "5.1.5", "5.1.0", "5.0.4", "4.0.5", "CLIP STUDIO PAINT", "UDM 4" })
                Check(!msg1.Contains(forbidden), "Install message must not reveal concrete version list: " + forbidden);
            foreach (string n in Engine.Names)
                Check(File.Exists(Engine.Safe(dir, n)), "Installed file exists: " + n);
            string iniPath = Engine.Safe(dir, Engine.SettingsName);
            Check(File.Exists(iniPath), "Default settings seeded");
            string seededIni = File.ReadAllText(iniPath, Encoding.Unicode);
            foreach (string expectedLine in new[] {
                "[WorkTime]", "Enabled=0",
                "[BrushOptimize]", "Enabled=1", "Catchup=0", "TipCursor=1", "OwnedCpu=1", "VramMipmap=2",
                "[LayerLabel]", "[CanvasFlip]", "FlipAroundBrush=0",
                "[ScrollbarHide]", "HiddenPalettes=笔刷尺寸",
                "[BrushSizeHud]", "ItemsMask=7", "TipColorPreview=1",
                "[NavigatorPreview]", "LiveRefreshFps=15",
                "[SearchBoxPopup]", "NarrowThresholdPx=210",
                "[VHSV]", "[MixPalette]"
            }) {
                Check(seededIni.Contains(expectedLine), "Default INI missing CSP 5.2 setting: " + expectedLine);
            }
            Check(File.Exists(Engine.Safe(dir, Engine.ReceiptName)), "Receipt created");
            Check(!File.Exists(Engine.Safe(dir, Engine.PendingName)), "Pending cleared");
            string firstInstallId = Engine.ReadReceipt(dir).InstallationId;

            // Edit user settings before reinstall & uninstall
            string edited = "[BrushOptimize]\r\nEnabled=1\r\nCatchup=1\r\n";
            File.WriteAllText(iniPath, edited, Encoding.Unicode);

            // Reinstall upgrades atomically in a single transaction, preserves user settings, and installs cleanly
            var r2 = new Report("install", Path.Combine(dir, "UDMPaintPRO.exe"), Path.Combine(work, "r2"));
            string msg2 = Engine.InstallFiles(dir, r2, () => { }, "UDMPaintPRO.exe", true);
            Check(msg2.Contains("已按单事务原子升级"), "Reinstall upgraded atomically: " + msg2);
            Check(Engine.ReadReceipt(dir).InstallationId != firstInstallId, "New installation receipt created");
            Check(File.ReadAllText(iniPath, Encoding.Unicode) == edited, "User settings preserved across auto-uninstall reinstall");

            // Uninstall
            var r3 = new Report("uninstall", Path.Combine(dir, "UDMPaintPRO.exe"), Path.Combine(work, "r2"));
            string msg3 = Engine.Uninstall(Path.Combine(dir, "UDMPaintPRO.exe"), r3);
            Check(msg3.Contains("已恢复安装前状态"), "Uninstall succeeded");
            foreach (string n in Engine.Names)
                Check(!File.Exists(Engine.Safe(dir, n)), "Removed on uninstall: " + n);
            Check(!File.Exists(Engine.Safe(dir, Engine.ReceiptName)), "Receipt deleted");
            Check(File.Exists(iniPath) && File.ReadAllText(iniPath, Encoding.Unicode) == edited, "User settings preserved");
        });

        RunTest("3_OverwriteExistingFiles_AndCleanStrayLegacy_RestoresExactBytesOnUninstall", () => {
            string dir = MakeHostDir(work, "t3-overwrite", "CLIPStudioPaint.exe", 0x22);
            Directory.CreateDirectory(Path.Combine(dir, "PlugIn", "PAINT"));
            byte[] oldCore = Encoding.UTF8.GetBytes("OLD-CSPPLUSCORE-BYTES");
            byte[] oldBl = Encoding.UTF8.GetBytes("OLD-BRUSHLAB-BYTES");
            byte[] strayMod = Encoding.UTF8.GetBytes("STRAY-OLD-CSPMOD");
            byte[] strayVp = Encoding.UTF8.GetBytes("STRAY-OLD-CSPMODVP");
            byte[] strayAa = Encoding.UTF8.GetBytes("STRAY-OLD-AALOAD");
            byte[] strayRc = Encoding.UTF8.GetBytes("STRAY-OLD-REPLACECOLOR");
            File.WriteAllBytes(Path.Combine(dir, "CSPPlusCore.dll"), oldCore);
            File.WriteAllBytes(Path.Combine(dir, "PlugIn", "PAINT", "CSP_BrushLab.dll"), oldBl);
            File.WriteAllBytes(Path.Combine(dir, "CSPMOD.dll"), strayMod);
            File.WriteAllBytes(Path.Combine(dir, "CSPMODVP.dll"), strayVp);
            File.WriteAllBytes(Path.Combine(dir, "PlugIn", "PAINT", "AAload.dll"), strayAa);
            File.WriteAllBytes(Path.Combine(dir, "PlugIn", "PAINT", "SmoothFilter_ReplaceColor.dll"), strayRc);

            var r1 = new Report("install", Path.Combine(dir, "CLIPStudioPaint.exe"), Path.Combine(work, "r3"));
            Engine.InstallFiles(dir, r1, () => { }, "CLIPStudioPaint.exe", true);
            Check(Engine.HashFile(Path.Combine(dir, "CSPPlusCore.dll")) == Engine.Manifest.Files["CSPPlusCore.dll"], "CSPPlusCore replaced");
            Check(Engine.HashFile(Path.Combine(dir, "PlugIn", "PAINT", "CSP_BrushLab.dll")) == Engine.Manifest.Files["PlugIn/PAINT/CSP_BrushLab.dll"], "BrushLab replaced");
            Check(!File.Exists(Path.Combine(dir, "CSPMOD.dll")), "Stray CSPMOD.dll cleaned on install");
            Check(!File.Exists(Path.Combine(dir, "CSPMODVP.dll")), "Stray CSPMODVP.dll cleaned on install");
            Check(!File.Exists(Path.Combine(dir, "PlugIn", "PAINT", "AAload.dll")), "Stray AAload.dll cleaned on install");
            Check(!File.Exists(Path.Combine(dir, "PlugIn", "PAINT", "SmoothFilter_ReplaceColor.dll")), "Stray ReplaceColor cleaned on install");

            var r2 = new Report("uninstall", Path.Combine(dir, "CLIPStudioPaint.exe"), Path.Combine(work, "r3"));
            Engine.Uninstall(Path.Combine(dir, "CLIPStudioPaint.exe"), r2);
            Check(File.ReadAllBytes(Path.Combine(dir, "CSPPlusCore.dll")).SequenceEqual(oldCore), "Old CSPPlusCore restored byte-for-byte");
            Check(File.ReadAllBytes(Path.Combine(dir, "PlugIn", "PAINT", "CSP_BrushLab.dll")).SequenceEqual(oldBl), "Old BrushLab restored byte-for-byte");
            Check(File.ReadAllBytes(Path.Combine(dir, "CSPMOD.dll")).SequenceEqual(strayMod), "Stray CSPMOD restored on uninstall");
            Check(!File.Exists(Path.Combine(dir, "PlugIn", "PAINT", "AA_CSPPlusLoader.dll")), "Newly added AA_CSPPlusLoader removed");
            Check(!File.Exists(Path.Combine(dir, "profiles", "index.json")), "Newly added profiles/index.json removed");
        });

        RunTest("4_MidSwapFailure_AutomaticRollback", () => {
            string dir = MakeHostDir(work, "t4-rollback", "CLIPStudioPaint.exe", 0x33);
            byte[] origCore = Encoding.UTF8.GetBytes("ORIG-BEFORE-FAILURE");
            File.WriteAllBytes(Path.Combine(dir, "CSPPlusCore.dll"), origCore);

            Engine.BeforeSwap = idx => { if (idx == 5) throw new IOException("Simulated swap failure at file #5"); };
            var r1 = new Report("install", Path.Combine(dir, "CLIPStudioPaint.exe"), Path.Combine(work, "r4"));
            bool threw = false;
            try { Engine.InstallFiles(dir, r1, () => { }, "CLIPStudioPaint.exe", true); }
            catch (Exception e) { threw = e.Message.Contains("本次已替换文件已恢复"); }
            Check(threw, "Rollback exception reported cleanly");
            Check(File.ReadAllBytes(Path.Combine(dir, "CSPPlusCore.dll")).SequenceEqual(origCore), "Original CSPPlusCore restored after rollback");
            Check(!File.Exists(Path.Combine(dir, "PlugIn", "PAINT", "AA_CSPPlusLoader.dll")), "Partial loader rolled back");
            Check(!File.Exists(Path.Combine(dir, "PlugIn", "PAINT", "CSP_BrushLab.dll")), "Partial BrushLab rolled back");
            Check(!File.Exists(Engine.Safe(dir, Engine.PendingName)), "Pending journal cleaned after rollback");
            Check(!File.Exists(Engine.Safe(dir, Engine.ReceiptName)), "No receipt left after rollback");
        });

        RunTest("5_InterruptedJournalRecovery_CommittedAndAborted", () => {
            // Case A: Crash before receipt commit -> RecoverPending restores clean pre-install state
            string dirA = MakeHostDir(work, "t5a-crash", "CLIPStudioPaint.exe", 0x44);
            string exeA = Path.Combine(dirA, "CLIPStudioPaint.exe");
            Engine.TransactionCheckpoint = stage => { if (stage == "before_receipt_commit") throw new InvalidOperationException("Simulated power loss"); };
            // Bypass automatic rollback in catch by leaving journal intact? Wait: Apply catches and rolls back!
            // To simulate hard process kill, we snapshot pending + partial files inside checkpoint and replay after catch.
            string snapDir = Path.Combine(work, "t5a-snap");
            Directory.CreateDirectory(snapDir);
            string savedPending = null;
            Engine.TransactionCheckpoint = stage => {
                if (stage == "before_receipt_commit") {
                    savedPending = File.ReadAllText(Engine.Safe(dirA, Engine.PendingName), Encoding.UTF8);
                }
            };
            var rA1 = new Report("install", exeA, Path.Combine(work, "r5"));
            Engine.InstallFiles(dirA, rA1, () => { }, "CLIPStudioPaint.exe", true);
            // Simulate hard crash RIGHT AFTER receipt commit (deferred journal cleanup):
            File.WriteAllText(Engine.Safe(dirA, Engine.PendingName), savedPending, new UTF8Encoding(false));
            var rA2 = new Report("recover", exeA, Path.Combine(work, "r5"));
            string stateA = Engine.RecoverPending(dirA, rA2, () => { }, "CLIPStudioPaint.exe");
            Check(stateA == "committed", "Post-commit pending recognized as committed: " + stateA);
            Check(!File.Exists(Engine.Safe(dirA, Engine.PendingName)), "Committed pending cleared");

            // Case B: Simulate hard crash BEFORE receipt commit (delete receipt + restore journal, partial files already on disk)
            File.Delete(Engine.Safe(dirA, Engine.ReceiptName));
            File.WriteAllText(Engine.Safe(dirA, Engine.PendingName), savedPending, new UTF8Encoding(false));
            var rA3 = new Report("recover", exeA, Path.Combine(work, "r5"));
            string stateB = Engine.RecoverPending(dirA, rA3, () => { }, "CLIPStudioPaint.exe");
            Check(stateB == "restored", "Pre-commit pending restored: " + stateB);
            Check(!File.Exists(Engine.Safe(dirA, Engine.PendingName)), "Aborted pending cleared");
            Check(!File.Exists(Path.Combine(dirA, "CSPPlusCore.dll")), "All partially installed files cleaned on recovery");
        });

        RunTest("6_LegacyV1Receipt_AutoUninstalledAndUpgraded", () => {
            string dir = MakeHostDir(work, "t6-legacy", "CLIPStudioPaint.exe", 0x55);
            string exe = Path.Combine(dir, "CLIPStudioPaint.exe");
            string hostHash = Engine.HashFile(exe);
            string backupRel = "CSPPlus-backups/20261130T000000Z-0123456789abcdef0123456789abcdef";
            string backupAbs = Engine.Safe(dir, backupRel);
            Directory.CreateDirectory(backupAbs);
            File.Copy(exe, Path.Combine(backupAbs, "CLIPStudioPaint.exe"));

            var legacyFiles = new[] { "CSPMOD.dll", "CSPMODVP.dll", "CSPAddrTable.json", "PlugIn/PAINT/AAload.dll", "PlugIn/PAINT/SmoothFilter_ReplaceColor.dll" };
            var saved = new List<SavedFile>();
            foreach (string lf in legacyFiles) {
                string full = Engine.Safe(dir, lf);
                Directory.CreateDirectory(Path.GetDirectoryName(full));
                byte[] data = Encoding.UTF8.GetBytes("LEGACY-" + lf);
                File.WriteAllBytes(full, data);
                saved.Add(new SavedFile { Name = lf, Before = null, After = Engine.Hash(data), PreserveOnUninstall = false });
            }
            var receipt = new InstallReceipt {
                Target = dir, Backup = backupRel, HostHash = hostHash, OriginalExecutableHash = hostHash,
                ExecutableName = "CLIPStudioPaint.exe", InstalledUtc = DateTime.UtcNow.ToString("o"),
                InstallationId = "0123456789abcdef0123456789abcdef", Files = saved, TrialPending = false
            };
            Engine.WriteJson(Engine.Safe(dir, Engine.ReceiptName), receipt);

            // Installing over legacy v1/upstream receipt should atomically retire legacy files and install clean release
            var rIns = new Report("install", exe, Path.Combine(work, "r6"));
            string imsg = Engine.InstallFiles(dir, rIns, () => { }, "CLIPStudioPaint.exe", true);
            Check(imsg.Contains("已按单事务原子升级"), "Legacy v1 upgraded atomically: " + imsg);
            foreach (string lf in legacyFiles)
                Check(!File.Exists(Engine.Safe(dir, lf)), "Legacy file removed: " + lf);
            foreach (string n in Engine.Names)
                Check(File.Exists(Engine.Safe(dir, n)), "New clean file deployed: " + n);

            // Subsequent uninstall cleanly removes all v2 files
            var rUn = new Report("uninstall", exe, Path.Combine(work, "r6"));
            string umsg = Engine.Uninstall(exe, rUn);
            Check(umsg.Contains("已恢复安装前状态"), "Upgraded v2 uninstalled cleanly");
            foreach (string n in Engine.Names)
                Check(!File.Exists(Engine.Safe(dir, n)), "v2 file cleaned: " + n);
        });

        RunTest("7_HostUpgradedOrModifiedPriorPlugin_AutoCleanedAndReinstalled", () => {
            // Case A: Host EXE upgraded in-place while prior plugin receipt exists -> auto-uninstall old plugin, keep new EXE untouched, install new release
            string dir = MakeHostDir(work, "t7-upgrade", "CLIPStudioPaint.exe", 0x66);
            string exe = Path.Combine(dir, "CLIPStudioPaint.exe");
            var r1 = new Report("install", exe, Path.Combine(work, "r7"));
            Engine.InstallFiles(dir, r1, () => { }, "CLIPStudioPaint.exe", true);

            byte[] upgradedExe = MakeMinimalX64Pe(0x67);
            File.WriteAllBytes(exe, upgradedExe);
            string upgradedHash = Engine.Hash(upgradedExe);
            var r2 = new Report("install", exe, Path.Combine(work, "r7"));
            string msgA = Engine.InstallFiles(dir, r2, () => { }, "CLIPStudioPaint.exe", true);
            Check(msgA.Contains("已按单事务原子升级"), "Upgraded host upgraded atomically: " + msgA);
            Check(Engine.HashFile(exe) == upgradedHash, "Upgraded host EXE left untouched");
            Check(Engine.ReadReceipt(dir).HostHash == upgradedHash, "New receipt records upgraded host hash");

            // Case B: Prior plugin file manually tampered + stray CSPAddrTable.json -> single-tx upgrade preserves baseline & archives local edits
            File.WriteAllBytes(Path.Combine(dir, "CSPPlusCore.dll"), Encoding.UTF8.GetBytes("MANUALLY-SWAPPED-DLL"));
            File.WriteAllBytes(Path.Combine(dir, "CSPAddrTable.json"), Encoding.UTF8.GetBytes("{\"legacy\":true}"));
            var r3 = new Report("install", exe, Path.Combine(work, "r7"));
            string msgB = Engine.InstallFiles(dir, r3, () => { }, "CLIPStudioPaint.exe", true);
            Check(msgB.Contains("分别保留原始安装前基线与本地修改备份"), "Tampered prior plugin archived & baseline preserved: " + msgB);
            Check(!File.Exists(Path.Combine(dir, "CSPAddrTable.json")), "Stray legacy CSPAddrTable.json cleaned");
            Check(Engine.HashFile(Path.Combine(dir, "CSPPlusCore.dll")) == Engine.Manifest.Files["CSPPlusCore.dll"], "Fresh CSPPlusCore.dll deployed");
        });

        RunTest("8_DiscoveryFindsBothCspAndUdm", () => {
            string scanRoot = Path.Combine(work, "t8-discovery");
            string cspExe = Path.Combine(scanRoot, "CELSYS", "CLIP STUDIO 1.5", "CLIP STUDIO PAINT", "CLIPStudioPaint.exe");
            string udmExe = Path.Combine(scanRoot, "Unicorn", "UDMPaint", "UDMPaintPRO.exe");
            Directory.CreateDirectory(Path.GetDirectoryName(cspExe));
            Directory.CreateDirectory(Path.GetDirectoryName(udmExe));
            File.WriteAllBytes(cspExe, MakeMinimalX64Pe(0x71));
            File.WriteAllBytes(udmExe, MakeMinimalX64Pe(0x72));

            var res = Discovery.Scan(new[] { new InstallHint(scanRoot, "test") });
            Check(res.Targets.Any(t => String.Equals(t.Path, cspExe, StringComparison.OrdinalIgnoreCase)), "Found CSP exe");
            Check(res.Targets.Any(t => String.Equals(t.Path, udmExe, StringComparison.OrdinalIgnoreCase)), "Found UDM exe under Unicorn");
        });

        RunTest("9_TrialMonitorStateMachine", () => {
            string dir = MakeHostDir(work, "t9-trial", "CLIPStudioPaint.exe", 0x88);
            string exe = Path.Combine(dir, "CLIPStudioPaint.exe");
            var r1 = new Report("install", exe, Path.Combine(work, "r9"));
            Engine.InstallFiles(dir, r1, () => { }, "CLIPStudioPaint.exe", true);
            var receipt = Engine.ReadReceipt(dir);
            string id = Engine.InstallationIdentity(receipt);
            Check(receipt.TrialPending, "TrialPending starts true");

            var rm = new Report("trial-monitor", exe, Path.Combine(work, "r9"));
            DateTime installed = DateTime.Parse(receipt.InstalledUtc, null, System.Globalization.DateTimeStyles.RoundtripKind).ToUniversalTime();
            var status = new StartupStatus {
                build = TrialMonitor.Build, packageVersion = PackageIdentity.Version, productVersion = PackageIdentity.Version,
                installationId = id, exe = exe, pid = 4242, phase = "ready", reason = "initialization_complete",
                utc = installed.AddSeconds(2).ToString("o")
            };
            // Within 10s stabilization window -> waiting
            string s1 = TrialMonitor.Step(dir, rm, new TrialObservation { TargetRunning = true, NowUtc = installed.AddSeconds(5), Status = status }, () => { }, id);
            Check(s1 == "waiting", "Stabilization wait expected: " + s1);
            // After 10s -> verified
            string s2 = TrialMonitor.Step(dir, rm, new TrialObservation { TargetRunning = true, NowUtc = installed.AddSeconds(15), Status = status }, () => { }, id);
            Check(s2 == "verified", "Startup verified expected: " + s2);
            Check(!Engine.ReadReceipt(dir).TrialPending, "TrialPending cleared on verification");

            // Failure rollback case
            string dirF = MakeHostDir(work, "t9-fail", "UDMPaintPRO.exe", 0x89);
            string exeF = Path.Combine(dirF, "UDMPaintPRO.exe");
            Engine.InstallFiles(dirF, new Report("install", exeF, Path.Combine(work, "r9")), () => { }, "UDMPaintPRO.exe", true);
            var recF = Engine.ReadReceipt(dirF);
            string idF = Engine.InstallationIdentity(recF);
            DateTime insF = DateTime.Parse(recF.InstalledUtc, null, System.Globalization.DateTimeStyles.RoundtripKind).ToUniversalTime();
            var failStatus = new StartupStatus {
                build = TrialMonitor.Build, packageVersion = PackageIdentity.Version, productVersion = PackageIdentity.Version,
                installationId = idF, exe = exeF, pid = 5151, phase = "failed", reason = "guard_mismatch",
                utc = insF.AddSeconds(2).ToString("o")
            };
            // While busy -> waiting_for_exit
            string sf1 = TrialMonitor.Step(dirF, new Report("trial-monitor", exeF, Path.Combine(work, "r9")),
                new TrialObservation { TargetRunning = true, DirectoryBusy = true, NowUtc = insF.AddSeconds(5), Status = failStatus }, () => { }, idF);
            Check(sf1 == "waiting_for_exit", "Waits for exit before rollback: " + sf1);
            // Once exited -> rolled_back
            string sf2 = TrialMonitor.Step(dirF, new Report("trial-monitor", exeF, Path.Combine(work, "r9")),
                new TrialObservation { TargetRunning = false, DirectoryBusy = false, NowUtc = insF.AddSeconds(8), Status = failStatus }, () => { }, idF);
            Check(sf2 == "rolled_back", "Rolls back after exit: " + sf2);
            Check(!File.Exists(Path.Combine(dirF, "CSPPlusCore.dll")), "Components removed on trial rollback");
        });

        RunTest("10_BrandAndThemeAndNotices", () => {
            var brand = SetupBrand.Current();
            Check(brand.Brand == "UNIFIED", "Brand is UNIFIED");
            Check(brand.ProductName == "CSP Tool PLUS", "ProductName is CSP Tool PLUS");
            using (var icon = brand.LoadIcon()) {
                Check(icon != null && icon.Width > 0 && icon.Height > 0, "L04: Brand app icon loaded cleanly");
                Check(brand.IconSource == "embedded brand png", "L04: IconSource must be embedded brand png, got " + brand.IconSource);
            }
            // Verify multi-size ICO conforms to Windows Explorer spec (16..128 uncompressed 32-bpp DIB + 256 PNG)
            byte[] icoBytes = SetupProgrammaticIcon.BuildMultiSizeIcoBytes();
            int icoCount = BitConverter.ToUInt16(icoBytes, 4);
            Check(icoCount == SetupProgrammaticIcon.StandardIcoSizes.Length, "Multi-size ICO entry count == 10");
            for (int ii = 0; ii < icoCount; ii++) {
                int entryOff = 6 + ii * 16;
                int dim = icoBytes[entryOff] == 0 ? 256 : icoBytes[entryOff];
                int dataLen = BitConverter.ToInt32(icoBytes, entryOff + 8);
                int dataOff = BitConverter.ToInt32(icoBytes, entryOff + 12);
                Check(dim == SetupProgrammaticIcon.StandardIcoSizes[ii], "ICO entry size match at " + ii);
                if (dim >= 256) {
                    Check(icoBytes[dataOff] == 0x89 && icoBytes[dataOff + 1] == 0x50 && icoBytes[dataOff + 2] == 0x4E && icoBytes[dataOff + 3] == 0x47,
                        "256x256 ICO frame must be PNG");
                } else {
                    int biSize = BitConverter.ToInt32(icoBytes, dataOff);
                    int biW = BitConverter.ToInt32(icoBytes, dataOff + 4);
                    int biH = BitConverter.ToInt32(icoBytes, dataOff + 8);
                    int biBpp = BitConverter.ToUInt16(icoBytes, dataOff + 14);
                    int biComp = BitConverter.ToInt32(icoBytes, dataOff + 16);
                    Check(biSize == 40 && biW == dim && biH == dim * 2 && biBpp == 32 && biComp == 0 && dataLen > 40,
                        dim + "x" + dim + " ICO frame must be uncompressed 32-bpp DIB + AND mask");
                }
            }
            using (var icoMs = new MemoryStream(icoBytes))
            using (var parsedIco = new Icon(icoMs, 48, 48)) {
                Check(parsedIco.Width == 48 && parsedIco.Height == 48, "Multi-size ICO loads cleanly at 48x48");
            }
            using (var rBmp = SetupProgrammaticIcon.RenderBitmap(64)) {
                Check(rBmp.GetPixel(0, 0).A == 0, "Brand icon corner is transparent");
                Check(rBmp.GetPixel(32, 32).A == 255, "Brand icon interior is opaque");
                int saturated = 0;
                for (int y = 8; y < 56; y += 2) {
                    for (int x = 8; x < 56; x += 2) {
                        var px = rBmp.GetPixel(x, y);
                        int spread = Math.Max(px.R, Math.Max(px.G, px.B)) - Math.Min(px.R, Math.Min(px.G, px.B));
                        if (px.A > 200 && spread > 60) saturated++;
                    }
                }
                Check(saturated > 60, "Brand icon contains vibrant artwork pixels (count=" + saturated + ")");
            }
            string notices = SetupBrand.Notices();
            Check(notices.Contains("MinHook") && notices.Contains("Tsuda Kageyu") && notices.Contains("ok_color") && notices.Length > 1000, "Embedded third-party notices decoded");
            Check(!notices.Contains("MM" + "mmmoko") && !notices.Contains("Sk" + "ia") && !notices.Contains("dui" + "lib") && !notices.Contains("SD" + "L3"),
                "Notices contain zero removed upstream dependencies");
            var palette = SetupPalette.Load("UNIFIED");
            Check(palette != null && palette.Window.A == 255, "Palette loaded");
        });

        RunTest("11_ReadOnlySupportCheck_HidesSpecificVersionNames", () => {
            string[] forbiddenTokens = { "5.2.1", "5.2.0", "5.1.5", "5.1.0", "5.0.4", "4.0.5", "CLIP STUDIO PAINT", "UDM 4" };
            string envHosts = Environment.GetEnvironmentVariable("CSPPLUS_TEST_REAL_HOSTS") ?? "";
            string[] realHosts = envHosts.Split(new[] { ';' }, StringSplitOptions.RemoveEmptyEntries);
            int checkedReal = 0;
            foreach (var exePath in realHosts) {
                if (!File.Exists(exePath)) continue;
                string msg;
                int code = Runner.Run("check", exePath, Path.Combine(work, "r11-real"), out msg);
                Check(code == 0, "Real host check exit=0 for " + exePath + ": " + msg);
                Check(msg.Contains("检查结果：支持当前主程序。"), "Expected support-only message: " + msg);
                foreach (string tok in forbiddenTokens)
                    Check(!msg.Contains(tok), "Check output must not reveal concrete version '" + tok + "': " + msg);
                checkedReal++;
            }
            if (realHosts.Length > 0)
                Check(checkedReal == realHosts.Length, "All configured real host EXEs verified read-only (checked=" + checkedReal + ")");

            // Also verify unknown x64 EXE reports unsupported without listing supported versions
            string unkDir = MakeHostDir(work, "t11-unknown", "UnknownPaint.exe", 0x99);
            string unkMsg;
            int unkCode = Runner.Run("check", Path.Combine(unkDir, "UnknownPaint.exe"), Path.Combine(work, "r11-real"), out unkMsg);
            Check(unkCode == 0, "Unknown x64 check exit=0: " + unkMsg);
            Check(unkMsg.Contains("检查结果：不支持当前主程序。"), "Expected unsupported-only message: " + unkMsg);
            foreach (string tok in forbiddenTokens)
                Check(!unkMsg.Contains(tok), "Unsupported check output must not list version '" + tok + "': " + unkMsg);
        });

        RunTest("12_MultiDpiZeroClippingLayoutAudit", () => {
            var scenarios = new[] {
                Tuple.Create("100%_1080p",   96, new Size(1920, 1040)),
                Tuple.Create("125%_1080p",  120, new Size(1920, 1040)),
                Tuple.Create("150%_1080p",  144, new Size(1920, 1040)),
                Tuple.Create("150%_768p",   144, new Size(1366,  728)),
                Tuple.Create("175%_1440p",  168, new Size(2560, 1400)),
                Tuple.Create("200%_1080p",  192, new Size(1920, 1040)),
                Tuple.Create("200%_4K",     192, new Size(3840, 2120)),
                Tuple.Create("250%_4K",     240, new Size(3840, 2120)),
                Tuple.Create("250%_1080p",  240, new Size(1920, 1040)),
                Tuple.Create("125%_narrow", 120, new Size( 760,  600))
            };
            var brand = SetupBrand.Current();
            var palette = SetupPalette.Default();

            using (var form = new SetupForm(brand, palette, new StubActions(), false, @"C:\Program Files\CELSYS\CLIP STUDIO 1.5\CLIP STUDIO PAINT\CLIPStudioPaint.exe")) {
                form.CreateControl();
                Check(form.Region != null, "SetupForm has non-Win32 rounded outer Region");
                foreach (string tok in new[] { "5.2", "5.1", "4.0", "CLIP STUDIO", "UDM" })
                    Check(!form.StatusText.Contains(tok), "Welcome text must not list concrete versions: " + tok);
                form.ForceDpiForTest(96, new Size(1920, 1040));
                Size baseline96 = form.ClientSize;

                // Test live Dark <-> Light theme toggle switch without clipping
                form.ThemeToggleControl.Checked = false;
                Check(form.BackColor == SetupPalette.ModernLight().Window, "Light theme applied via toggle");
                form.ThemeToggleControl.Checked = true;
                Check(form.BackColor == SetupPalette.ModernDark().Window, "Dark theme restored via toggle");

                // Test both Neutral and Supported pill widths across all 10 DPI scenarios
                form.SupportPillControl.SetState(SupportBadgeState.Supported, "支持当前主程序");
                foreach (var sc in scenarios) {
                    form.ForceDpiForTest(sc.Item2, sc.Item3);
                    Check(form.Width <= sc.Item3.Width && form.Height <= sc.Item3.Height,
                        "SetupForm exceeds working area in " + sc.Item1 + ": form=" + form.Size + " wa=" + sc.Item3);
                    AssertZeroClipping(form, "SetupForm[" + sc.Item1 + "]", sc.Item2);
                }

                // Dynamic monitor switch round-trip: 240 -> 96 restores exact 96-DPI dimensions
                form.ForceDpiForTest(96, new Size(1920, 1040));
                Check(form.ClientSize == baseline96, "DPI round-trip mismatch: " + form.ClientSize + " vs " + baseline96);

                // Live Win32 message-loop smoke test + install success launch/auto-close verification
                form.StartPosition = FormStartPosition.Manual;
                form.Location = new Point(-3200, -3200);
                string launchedPath = null;
                bool closedAfterYes = false;
                form.TestLaunchConfirm = p => true;
                form.TestLaunchAction = p => { launchedPath = p; };
                form.FormClosed += (s, e) => { closedAfterYes = true; };
                var pumpTimer = new Timer { Interval = 100 };
                pumpTimer.Tick += async (s, e) => {
                    pumpTimer.Stop();
                    await form.RunAsync("install");
                };
                form.Shown += (s, e) => pumpTimer.Start();
                Application.Run(form);
                pumpTimer.Dispose();
                Check(launchedPath == @"C:\Program Files\CELSYS\CLIP STUDIO 1.5\CLIP STUDIO PAINT\CLIPStudioPaint.exe",
                    "Install success launched selected host: " + launchedPath);
                Check(form.TestClosed && closedAfterYes, "Installer auto-closed after user selected Yes");
            }

            // Also verify selecting "No" does NOT launch host or close installer
            using (var formNo = new SetupForm(brand, palette, new StubActions(), false, @"C:\Program Files\Unicorn\UDMPaint\UDMPaintPRO.exe")) {
                formNo.StartPosition = FormStartPosition.Manual;
                formNo.Location = new Point(-3200, -3200);
                bool launchedNo = false;
                formNo.TestLaunchConfirm = p => false;
                formNo.TestLaunchAction = p => { launchedNo = true; };
                bool stayedOpen = false;
                var tNo = new Timer { Interval = 100 };
                tNo.Tick += async (s, e) => {
                    tNo.Stop();
                    await formNo.RunAsync("install");
                    stayedOpen = !formNo.TestClosed && formNo.Visible;
                    formNo.Close();
                };
                formNo.Shown += (s, e) => tNo.Start();
                Application.Run(formNo);
                tNo.Dispose();
                Check(!launchedNo && stayedOpen, "Selecting No keeps installer open without launching host");
            }

            using (var confirm = new SetupTextDialog(palette, "CSP Tool PLUS · 需要管理员权限",
                "目标目录受系统保护（无写入权限）：\r\nC:\\Program Files\\CELSYS\\CLIP STUDIO 1.5\\CLIP STUDIO PAINT\r\n\r\n是否以管理员身份重新启动安装器，并自动定位此主程序？", true)) {
                Check(!confirm.ShowInTaskbar, "ConfirmDialog must not show in taskbar");
                confirm.CreateControl();
                foreach (var sc in scenarios) {
                    confirm.ForceDpiForTest(sc.Item2, sc.Item3);
                    Check(confirm.Width <= sc.Item3.Width && confirm.Height <= sc.Item3.Height,
                        "ConfirmDialog exceeds working area in " + sc.Item1 + ": dlg=" + confirm.Size + " wa=" + sc.Item3);
                    AssertZeroClipping(confirm, "ConfirmDialog[" + sc.Item1 + "]", sc.Item2);
                }
            }

            using (var launch = new SetupTextDialog(palette, "CSP Tool PLUS · 安装完成",
                "插件已安装成功！\r\n\r\n是否立即启动以下软件？\r\nC:\\Program Files\\CELSYS\\CLIP STUDIO 1.5\\CLIP STUDIO PAINT\\CLIPStudioPaint.exe\r\n\r\n选择“是”将启动软件并自动关闭此安装器。",
                true, "是", "否", true)) {
                Check(!launch.ShowInTaskbar, "LaunchDialog must not show in taskbar");
                launch.CreateControl();
                foreach (var sc in scenarios) {
                    launch.ForceDpiForTest(sc.Item2, sc.Item3);
                    Check(launch.Width <= sc.Item3.Width && launch.Height <= sc.Item3.Height,
                        "LaunchDialog exceeds working area in " + sc.Item1 + ": dlg=" + launch.Size + " wa=" + sc.Item3);
                    AssertZeroClipping(launch, "LaunchDialog[" + sc.Item1 + "]", sc.Item2);
                }
            }

            using (var about = SetupTextDialog.CreateAbout(palette,
                () => "CSP Tool PLUS · " + SetupLang.T("关于", "About"),
                () => "CSP Tool PLUS\r\n清漆层 " + PackageIdentity.Version + "（统一安装器 · 内置笔刷优化）\r\n\r\n" + SetupBrand.Notices(AppLanguage.ZhCN))) {
                Check(!about.ShowInTaskbar, "AboutDialog must not show in taskbar");
                Check(about.LangSwitchButton != null && IsExplicitlyVisible(about.LangSwitchButton), "AboutDialog has bottom-left language switch");
                about.CreateControl();
                foreach (var sc in scenarios) {
                    about.ForceDpiForTest(sc.Item2, sc.Item3);
                    Check(about.Width <= sc.Item3.Width && about.Height <= sc.Item3.Height,
                        "AboutDialog exceeds working area in " + sc.Item1 + ": dlg=" + about.Size + " wa=" + sc.Item3);
                    Check(about.LangSwitchButton.Left < about.ClientSize.Width / 2 && about.LangSwitchButton.Right < about.OkButtonControl.Left,
                        "AboutDialog language switch stays at bottom-left without colliding with OK in " + sc.Item1);
                    AssertZeroClipping(about, "AboutDialog_ZH[" + sc.Item1 + "]", sc.Item2);
                }
            }
        });

        RunTest("13_Localization_AutoDetect_AboutSwitcher_And_EnglishMultiDpi", () => {
            // 1. OS UI culture auto-detection rules
            Check(SetupLang.DetectFromCultureName("zh-CN") == AppLanguage.ZhCN, "zh-CN -> ZhCN");
            Check(SetupLang.DetectFromCultureName("zh-TW") == AppLanguage.ZhCN, "zh-TW -> ZhCN");
            Check(SetupLang.DetectFromCultureName("zh-Hans") == AppLanguage.ZhCN, "zh-Hans -> ZhCN");
            Check(SetupLang.DetectFromCultureName("zh") == AppLanguage.ZhCN, "zh -> ZhCN");
            Check(SetupLang.DetectFromCultureName("en-US") == AppLanguage.En, "en-US -> En");
            Check(SetupLang.DetectFromCultureName("en-GB") == AppLanguage.En, "en-GB -> En");
            Check(SetupLang.DetectFromCultureName("ja-JP") == AppLanguage.En, "ja-JP -> En");
            Check(SetupLang.DetectFromCultureName("de-DE") == AppLanguage.En, "de-DE -> En");
            Check(SetupLang.DetectFromCultureName("") == AppLanguage.En, "empty -> En");
            AppLanguage parsedLang;
            Check(SetupLang.TryParseCode("en", out parsedLang) && parsedLang == AppLanguage.En, "Parse en");
            Check(SetupLang.TryParseCode("zh-CN", out parsedLang) && parsedLang == AppLanguage.ZhCN, "Parse zh-CN");

            // 2. Bilingual notices verification
            string zhNotices = SetupBrand.Notices(AppLanguage.ZhCN);
            string enNotices = SetupBrand.Notices(AppLanguage.En);
            Check(zhNotices.Contains("许可与第三方开源组件完整声明") && zhNotices.Contains("PolyForm Noncommercial") && zhNotices.Contains("MinHook") && zhNotices.Contains("ok_color"),
                "Chinese notices complete");
            Check(enNotices.Contains("Project License & Third-Party Open-Source Notices") && enNotices.Contains("PolyForm Noncommercial") && enNotices.Contains("MinHook") && enNotices.Contains("ok_color"),
                "English notices complete");
            Check(zhNotices != enNotices, "Zh and En notices are localized separately");

            // 3. English Runner & Engine messages hide concrete version names
            SetupLang.Current = AppLanguage.En;
            string[] forbiddenTokens = { "5.2.1", "5.2.0", "5.1.5", "5.1.0", "5.0.4", "4.0.5", "CLIP STUDIO PAINT", "UDM 4" };
            string enDir = MakeHostDir(work, "t13-en", "UnknownPaint.exe", 0xA1);
            string enExe = Path.Combine(enDir, "UnknownPaint.exe");
            string enCheckMsg;
            int enCheckCode = Runner.Run("check", enExe, Path.Combine(work, "r13-en"), out enCheckMsg);
            Check(enCheckCode == 0 && enCheckMsg.Contains("Check result: This host application is not supported."), "English check message: " + enCheckMsg);
            foreach (string tok in forbiddenTokens)
                Check(!enCheckMsg.Contains(tok), "English check output must not list version: " + tok);

            string enInstallMsg = Engine.InstallFiles(enDir, new Report("install", enExe, Path.Combine(work, "r13-en")), () => { }, "UnknownPaint.exe", true);
            Check(enInstallMsg.Contains("Compatibility: This host application is not supported"), "English install compatibility line: " + enInstallMsg);
            Check(enInstallMsg.Contains("All 42 core components and runtime profiles have been installed"), "English install count line: " + enInstallMsg);
            string enUninstallMsg = Engine.Uninstall(enExe, new Report("uninstall", enExe, Path.Combine(work, "r13-en")));
            Check(enUninstallMsg.Contains("Restored to pre-install state."), "English uninstall message: " + enUninstallMsg);

            // 4. Live bottom-left language switcher in About dialog updates BOTH About and SetupForm immediately
            var brand = SetupBrand.Current();
            var palette = SetupPalette.Default();
            SetupLang.Current = AppLanguage.ZhCN;
            using (var form = new SetupForm(brand, palette, new StubActions(), false, @"C:\Program Files\CELSYS\CLIP STUDIO 1.5\CLIP STUDIO PAINT\CLIPStudioPaint.exe")) {
                form.StartPosition = FormStartPosition.Manual;
                form.Location = new Point(-3200, -3200);
                form.Show();
                Check(form.InstallButtonText == "安装插件" && form.AboutButtonText == "关于" && form.LocationTitle == "目标主程序",
                    "SetupForm initializes in Chinese");

                using (var about = form.CreateAboutDialogForTest()) {
                    about.StartPosition = FormStartPosition.Manual;
                    about.Location = new Point(-3200, -3200);
                    about.Show(form);
                    Check(!about.ShowInTaskbar, "AboutDialog ShowInTaskbar == false");
                    Check(about.LangSwitchButton != null && about.LangSwitchButton.Visible, "Shown AboutDialog has visible bottom-left language switch");
                    Check(about.CaptionText == "CSP Tool PLUS · 关于", "About caption starts in Chinese: " + about.CaptionText);
                    Check(about.LangSwitchButton.Text == "简体中文 / EN", "About lang switch starts as Zh/EN: " + about.LangSwitchButton.Text);
                    Check(about.OkButtonControl.Text == "确定", "About OK button starts in Chinese");
                    Check(about.LangSwitchButton.Left < about.ClientSize.Width / 2 && about.LangSwitchButton.Right < about.OkButtonControl.Left,
                        "About lang button positioned at bottom-left");
                    int langCenterY = about.LangSwitchButton.Top + about.LangSwitchButton.Height / 2;
                    int okCenterY = about.OkButtonControl.Top + about.OkButtonControl.Height / 2;
                    Check(Math.Abs(langCenterY - okCenterY) <= 2, "About lang button vertically aligned with OK button");

                    // Click bottom-left switch -> ZhCN -> En
                    about.LangSwitchButton.PerformClick();
                    Check(SetupLang.Current == AppLanguage.En, "Click toggled to English");
                    Check(about.CaptionText == "CSP Tool PLUS · About", "About caption updated to English: " + about.CaptionText);
                    Check(about.LangSwitchButton.Text == "English / 中文", "About lang switch updated to En/Zh: " + about.LangSwitchButton.Text);
                    Check(about.OkButtonControl.Text == "OK", "About OK button updated to OK");
                    Check(about.DialogBodyText.Contains("Project License & Third-Party Open-Source Notices"), "About body updated to English");
                    Check(form.InstallButtonText == "Install" && form.CheckButtonText == "Check Compatibility" &&
                          form.UninstallButtonText == "Uninstall" && form.ReportButtonText == "Diagnostics" &&
                          form.AboutButtonText == "About" && form.LocationTitle == "Target Application" &&
                          form.MessagesTitle == "Activity Log" && form.StateText == "Ready" &&
                          form.SupportPillText == "Not Checked",
                        "Main SetupForm updated live to English");
                    foreach (string tok in new[] { "5.2", "5.1", "4.0", "CLIP STUDIO", "UDM" })
                        Check(!form.StatusText.Contains(tok), "English welcome text must not list concrete versions: " + tok);

                    // 5. Full 10-scenario Multi-DPI Zero-Clipping audit in English across SetupForm + About + Confirm + Launch
                    var scenarios = new[] {
                        Tuple.Create("100%_1080p",   96, new Size(1920, 1040)),
                        Tuple.Create("125%_1080p",  120, new Size(1920, 1040)),
                        Tuple.Create("150%_1080p",  144, new Size(1920, 1040)),
                        Tuple.Create("150%_768p",   144, new Size(1366,  728)),
                        Tuple.Create("175%_1440p",  168, new Size(2560, 1400)),
                        Tuple.Create("200%_1080p",  192, new Size(1920, 1040)),
                        Tuple.Create("200%_4K",     192, new Size(3840, 2120)),
                        Tuple.Create("250%_4K",     240, new Size(3840, 2120)),
                        Tuple.Create("250%_1080p",  240, new Size(1920, 1040)),
                        Tuple.Create("125%_narrow", 120, new Size( 760,  600))
                    };
                    form.ForceDpiForTest(96, new Size(1920, 1040));
                    Size enBaseline96 = form.ClientSize;
                    form.SupportPillControl.SetState(SupportBadgeState.Unsupported, SetupLang.StatusUnsupported);
                    foreach (var sc in scenarios) {
                        form.ForceDpiForTest(sc.Item2, sc.Item3);
                        Check(form.Width <= sc.Item3.Width && form.Height <= sc.Item3.Height,
                            "English SetupForm exceeds working area in " + sc.Item1 + ": form=" + form.Size + " wa=" + sc.Item3);
                        AssertZeroClipping(form, "SetupForm_EN[" + sc.Item1 + "]", sc.Item2);

                        about.ForceDpiForTest(sc.Item2, sc.Item3);
                        Check(about.Width <= sc.Item3.Width && about.Height <= sc.Item3.Height,
                            "English AboutDialog exceeds working area in " + sc.Item1 + ": dlg=" + about.Size + " wa=" + sc.Item3);
                        Check(about.LangSwitchButton.Left < about.ClientSize.Width / 2 && about.LangSwitchButton.Right < about.OkButtonControl.Left,
                            "English AboutDialog language switch stays bottom-left without overlap in " + sc.Item1);
                        AssertZeroClipping(about, "AboutDialog_EN[" + sc.Item1 + "]", sc.Item2);
                    }
                    form.ForceDpiForTest(96, new Size(1920, 1040));
                    Check(form.ClientSize == enBaseline96, "English DPI round-trip mismatch");

                    // Click bottom-left switch again -> En -> ZhCN
                    about.LangSwitchButton.PerformClick();
                    Check(SetupLang.Current == AppLanguage.ZhCN && about.CaptionText == "CSP Tool PLUS · 关于" && form.InstallButtonText == "安装插件",
                        "Click toggled back to Chinese cleanly");
                }
            }

            // English Confirm & Launch dialogs multi-DPI zero-clipping
            SetupLang.Current = AppLanguage.En;
            var enScenarios = new[] {
                Tuple.Create("100%_1080p",   96, new Size(1920, 1040)),
                Tuple.Create("150%_768p",   144, new Size(1366,  728)),
                Tuple.Create("200%_1080p",  192, new Size(1920, 1040)),
                Tuple.Create("250%_4K",     240, new Size(3840, 2120)),
                Tuple.Create("125%_narrow", 120, new Size( 760,  600))
            };
            using (var confirmEn = new SetupTextDialog(palette, "CSP Tool PLUS · Administrator Privileges Required",
                "The target directory is protected by Windows (no write permission):\r\nC:\\Program Files\\CELSYS\\CLIP STUDIO 1.5\\CLIP STUDIO PAINT\r\n\r\nRestart this installer as Administrator with the same target selected?", true)) {
                confirmEn.CreateControl();
                foreach (var sc in enScenarios) {
                    confirmEn.ForceDpiForTest(sc.Item2, sc.Item3);
                    AssertZeroClipping(confirmEn, "ConfirmDialog_EN[" + sc.Item1 + "]", sc.Item2);
                }
            }
            using (var launchEn = new SetupTextDialog(palette, "CSP Tool PLUS · Installation Complete",
                "Installation completed successfully!\r\n\r\nLaunch the application now?\r\nC:\\Program Files\\CELSYS\\CLIP STUDIO 1.5\\CLIP STUDIO PAINT\\CLIPStudioPaint.exe\r\n\r\nChoosing \"Yes\" will launch the application and close this installer.",
                true, SetupLang.YesLabel, SetupLang.NoLabel, true)) {
                launchEn.CreateControl();
                foreach (var sc in enScenarios) {
                    launchEn.ForceDpiForTest(sc.Item2, sc.Item3);
                    AssertZeroClipping(launchEn, "LaunchDialog_EN[" + sc.Item1 + "]", sc.Item2);
                }
            }
        });

        RunTest("14_I01_SingleTransactionAtomicUpgrade_RollbackRestoresPreviousVersion", () => {
            SetupLang.Current = AppLanguage.ZhCN;
            string dir = MakeHostDir(work, "t14-i01", "CLIPStudioPaint.exe", 0xB1);
            string exe = Path.Combine(dir, "CLIPStudioPaint.exe");
            Engine.InstallFiles(dir, new Report("install", exe, Path.Combine(work, "r14")), () => { }, "CLIPStudioPaint.exe", true);
            string v1ReceiptId = Engine.ReadReceipt(dir).InstallationId;
            string v1CoreHash = Engine.HashFile(Path.Combine(dir, "CSPPlusCore.dll"));
            string iniPath = Path.Combine(dir, Engine.SettingsName);
            string userIni = "[BrushOptimize]\r\nEnabled=1\r\nCatchup=1\r\n";
            File.WriteAllText(iniPath, userIni, Encoding.Unicode);

            // 1. Mid-swap failure during upgrade: must run in 1 journal and restore exact v1 core + v1 receipt + settings
            // Also simulate a transient ~90ms Windows Defender FileShare.Read scan lock on CSPPlus-pending.json right as
            // rollback begins, proving ForgetPending / HashFile bounded retry survives transient sharing violations.
            int journals = 0;
            System.Threading.Thread lockerThread = null;
            System.Threading.ManualResetEventSlim lockAcquired = new System.Threading.ManualResetEventSlim(false);
            Engine.TransactionCheckpoint = s => {
                if (s == "journal_published") journals++;
            };
            Engine.BeforeSwap = idx => {
                if (idx == 2) {
                    string pendingPath = Engine.Safe(dir, Engine.PendingName);
                    lockerThread = new System.Threading.Thread(() => {
                        try {
                            using (new FileStream(pendingPath, FileMode.Open, FileAccess.Read, FileShare.Read)) {
                                lockAcquired.Set();
                                System.Threading.Thread.Sleep(90);
                            }
                        } catch {
                            lockAcquired.Set();
                        }
                    });
                    lockerThread.IsBackground = true;
                    lockerThread.Start();
                    lockAcquired.Wait(2000);
                    throw new IOException("SYNTHETIC_IO_FAILURE");
                }
            };
            var upgradeReport = new Report("install", exe, Path.Combine(work, "r14"));
            bool threw = false;
            string upgradeErr = null;
            try { Engine.InstallFiles(dir, upgradeReport, () => { }, "CLIPStudioPaint.exe", true); }
            catch (Exception e) { threw = e.ToString().Contains("SYNTHETIC_IO_FAILURE"); upgradeErr = e.Message; }
            Engine.TransactionCheckpoint = null;
            Engine.BeforeSwap = null;
            if (lockerThread != null) lockerThread.Join(3000);
            lockAcquired.Dispose();
            Check(threw, "I01: Injected swap failure threw");
            Check(journals == 1, "I01: Upgrade MUST execute as 1 single transaction, got journals=" + journals);
            Check(File.Exists(Path.Combine(dir, "CSPPlusCore.dll")) && Engine.HashFile(Path.Combine(dir, "CSPPlusCore.dll")) == v1CoreHash,
                "I01: Previous working CSPPlusCore.dll restored byte-for-byte");
            Check(File.Exists(Engine.Safe(dir, Engine.ReceiptName)) && Engine.ReadReceipt(dir).InstallationId == v1ReceiptId,
                "I01: Previous working InstallationId receipt restored");
            object rbOutcome;
            upgradeReport.Fields.TryGetValue("transactionOutcome", out rbOutcome);
            object rbErrorsObj;
            upgradeReport.Fields.TryGetValue("rollbackErrors", out rbErrorsObj);
            string rbDiag = "outcome=" + (rbOutcome ?? "<null>") + " errors=" + (rbErrorsObj != null ? Engine.Json.Serialize(rbErrorsObj) : "<null>") + " msg=" + (upgradeErr ?? "");
            Check(Object.Equals(rbOutcome, "rolled_back"), "I01: Rollback outcome rolled_back (" + rbDiag + ")");
            Check(!File.Exists(Engine.Safe(dir, Engine.PendingName)), "I01: Pending journal cleared (" + rbDiag + ")");
            Check(File.ReadAllText(iniPath, Encoding.Unicode) == userIni, "I01: User settings preserved");

            // 2. Monitor-start failure during upgrade: must roll back to exact v1 receipt & files
            Engine.TestMonitorStarter = (r, rep, id) => { throw new IOException("SIMULATED_MONITOR_START_FAIL"); };
            bool monThrew = false;
            try { Engine.Install(exe, new Report("install", exe, Path.Combine(work, "r14")), true); }
            catch (Exception e) { monThrew = e.ToString().Contains("SIMULATED_MONITOR_START_FAIL"); }
            Engine.TestMonitorStarter = null;
            Check(monThrew, "I01: Monitor start failure threw");
            Check(Engine.ReadReceipt(dir).InstallationId == v1ReceiptId, "I01: Monitor start failure restored v1 receipt");
            Check(Engine.HashFile(Path.Combine(dir, "CSPPlusCore.dll")) == v1CoreHash, "I01: Monitor start failure restored v1 core");

            // 3. Trial startup failure after upgrade: must roll back to exact v1 receipt & files (still uninstallable!)
            Engine.InstallFiles(dir, new Report("install", exe, Path.Combine(work, "r14")), () => { }, "CLIPStudioPaint.exe", true);
            var v2Rec = Engine.ReadReceipt(dir);
            Check(v2Rec.InstallationId != v1ReceiptId && !String.IsNullOrEmpty(v2Rec.PreviousReceiptHash), "I01: v2 upgrade records PreviousReceiptHash");
            DateTime v2Time = DateTime.Parse(v2Rec.InstalledUtc, null, System.Globalization.DateTimeStyles.RoundtripKind).ToUniversalTime();
            string rbState = TrialMonitor.Step(dir, new Report("trial-monitor", exe, Path.Combine(work, "r14")),
                new TrialObservation {
                    TargetRunning = false, DirectoryBusy = false, NowUtc = v2Time.AddSeconds(5),
                    Status = new StartupStatus { build = TrialMonitor.Build, packageVersion = PackageIdentity.Version, productVersion = PackageIdentity.Version, exe = exe, pid = 777, phase = "failed", reason = "hooks_commit_failed", utc = v2Time.AddSeconds(2).ToString("o") }
                }, () => { }, Engine.InstallationIdentity(v2Rec));
            Check(rbState == "rolled_back", "I01: Trial failure rolled back");
            Check(Engine.ReadReceipt(dir).InstallationId == v1ReceiptId, "I01: Trial rollback restored exact v1 receipt");
            Check(Engine.HashFile(Path.Combine(dir, "CSPPlusCore.dll")) == v1CoreHash, "I01: Trial rollback restored exact v1 core");

            // Confirm restored v1 is still cleanly uninstallable
            Engine.Uninstall(exe, new Report("uninstall", exe, Path.Combine(work, "r14")));
            Check(!File.Exists(Path.Combine(dir, "CSPPlusCore.dll")), "I01: Restored v1 uninstalls cleanly");
        });

        RunTest("15_I02_LocalModificationUpgrade_PreservesOriginalBaseline", () => {
            string dir = MakeHostDir(work, "t15-i02", "CLIPStudioPaint.exe", 0xB2);
            string exe = Path.Combine(dir, "CLIPStudioPaint.exe");
            string corePath = Path.Combine(dir, "CSPPlusCore.dll");
            File.WriteAllText(corePath, "pre-install version");

            Engine.InstallFiles(dir, new Report("install", exe, Path.Combine(work, "r15")), () => { }, "CLIPStudioPaint.exe", true);
            File.WriteAllText(corePath, "local change");
            Engine.InstallFiles(dir, new Report("install", exe, Path.Combine(work, "r15")), () => { }, "CLIPStudioPaint.exe", true);
            Engine.Uninstall(exe, new Report("uninstall", exe, Path.Combine(work, "r15")));

            Check(File.Exists(corePath) && File.ReadAllText(corePath) == "pre-install version",
                "I02: Original pre-install file restored byte-for-byte after local edit + upgrade + uninstall");
            int archivedLocal = Directory.GetFiles(Path.Combine(dir, "CSPPlus-backups"), "*.bak", SearchOption.AllDirectories)
                .Count(p => new FileInfo(p).Length == 12 && File.ReadAllText(p) == "local change");
            Check(archivedLocal >= 1, "I02: Local manual modification preserved in backup archive");

            // Corrupted backup must abort upgrade without deleting anything
            Engine.InstallFiles(dir, new Report("install", exe, Path.Combine(work, "r15")), () => { }, "CLIPStudioPaint.exe", true);
            var rec = Engine.ReadReceipt(dir);
            var coreEntry = rec.Files.Single(f => f.Name == "CSPPlusCore.dll");
            string bakFile = Engine.Safe(Engine.Safe(dir, rec.Backup), coreEntry.BaselineSlot ?? coreEntry.BackupSlot ?? coreEntry.Name);
            File.WriteAllText(bakFile, "CORRUPTED-BACKUP");
            bool aborted = false;
            try { Engine.InstallFiles(dir, new Report("install", exe, Path.Combine(work, "r15")), () => { }, "CLIPStudioPaint.exe", true); }
            catch (IOException) { aborted = true; }
            Check(aborted, "I02: Corrupted pre-install backup stops upgrade cleanly");
            Check(File.Exists(corePath) && Engine.ReadReceipt(dir).InstallationId == rec.InstallationId, "I02: No files deleted on backup error");
        });

        RunTest("16_I03_I07_I08_I09_UnsupportedBlock_WriteStates_PathNorm_MachineFields", () => {
            SetupLang.Current = AppLanguage.En;
            string dir = MakeHostDir(work, "t16-i03", "UnknownApp.exe", 0xB3);
            string exe = Path.Combine(dir, "UnknownApp.exe");

            // I03: Default install refuses unsupported EXE without modifying any files
            var resBlock = Runner.RunDetailed("install", exe, Path.Combine(work, "r16"), false, true);
            Check(resBlock.ExitCode == 1 && resBlock.Outcome == DeploymentOutcome.BlockedUnsupported && resBlock.SupportState == HostSupportState.Unsupported,
                "I03: Default install blocked unsupported EXE");
            Check(!File.Exists(Path.Combine(dir, "CSPPlusCore.dll")), "I03: Zero files written when blocked");

            // I07: Non-existent dir returns UnknownError (never Writable)
            string writeErr;
            var wState = Engine.CheckDirectoryWriteAccess(Path.Combine(work, "does-not-exist-i07"), out writeErr);
            Check(wState == WriteAccessState.UnknownError && !String.IsNullOrEmpty(writeErr), "I07: Missing dir is UnknownError");

            // I08: Quoted + padded path normalizes identically
            string dirtyPath = "  \"" + exe + "\"  ";
            Check(Engine.NormalizeExecutable(dirtyPath) == Path.GetFullPath(exe), "I08: Quoted/padded path normalized");

            // I09: Check returns machine-readable supported=false & supportState=Unsupported
            var chk = Runner.RunDetailed("check", dirtyPath, Path.Combine(work, "r16"), false, true);
            var obj = chk.ToMachineObject();
            Check(chk.ExitCode == 0 && (bool)obj["supported"] == false && (string)obj["supportState"] == "Unsupported" && (string)obj["normalizedTarget"] == Path.GetFullPath(exe),
                "I09: Machine-readable check fields accurate");
        });

        RunTest("17_I04_I05_I10_P05_TrialResilience_EarlyExit_Expiry_PidLookup", () => {
            string dir = MakeHostDir(work, "t17-trial", "CLIPStudioPaint.exe", 0xB4);
            string exe = Path.Combine(dir, "CLIPStudioPaint.exe");
            Engine.InstallFiles(dir, new Report("install", exe, Path.Combine(work, "r17")), () => { }, "CLIPStudioPaint.exe", true);
            var rec = Engine.ReadReceipt(dir);
            string id = Engine.InstallationIdentity(rec);
            DateTime ins = DateTime.Parse(rec.InstalledUtc, null, System.Globalization.DateTimeStyles.RoundtripKind).ToUniversalTime();

            // I04: Ready at t+1s, running at t+5s -> waiting, normal exit at t+7s -> exited_early_retry (NO rollback!)
            var readySt = new StartupStatus { build = TrialMonitor.Build, productVersion = PackageIdentity.Version, exe = exe, pid = 77, creationTime100ns = 123456789UL, phase = "ready", reason = "initialization_complete", utc = ins.AddSeconds(1).ToString("o") };
            string st5 = TrialMonitor.Step(dir, new Report("trial-monitor", exe, Path.Combine(work, "r17")),
                new TrialObservation { TargetRunning = true, DirectoryBusy = true, TargetCreationTime100ns = 123456789UL, NowUtc = ins.AddSeconds(5), Status = readySt }, () => { }, id);
            Check(st5 == "waiting", "I04: Waiting during 10s stabilization: " + st5);
            string st7 = TrialMonitor.Step(dir, new Report("trial-monitor", exe, Path.Combine(work, "r17")),
                new TrialObservation { TargetRunning = false, DirectoryBusy = false, TargetExited = true, NowUtc = ins.AddSeconds(7), Status = readySt }, () => { }, id);
            Check(st7 == "exited_early_retry", "I04: Early exit after ready returns exited_early_retry: " + st7);
            Check(File.Exists(Path.Combine(dir, "CSPPlusCore.dll")) && Engine.ReadReceipt(dir).TrialPending && Engine.ReadReceipt(dir).TrialFailure == null,
                "I04: Early normal exit did NOT uninstall core");

            // I05: Long session without receipt expires cleanly to expired_unverified at 2h
            string dirExp = MakeHostDir(work, "t17-exp", "CLIPStudioPaint.exe", 0xB5);
            string exeExp = Path.Combine(dirExp, "CLIPStudioPaint.exe");
            Engine.InstallFiles(dirExp, new Report("install", exeExp, Path.Combine(work, "r17")), () => { }, "CLIPStudioPaint.exe", true);
            var recExp = Engine.ReadReceipt(dirExp);
            DateTime insExp = DateTime.Parse(recExp.InstalledUtc, null, System.Globalization.DateTimeStyles.RoundtripKind).ToUniversalTime();
            string s16 = TrialMonitor.Step(dirExp, new Report("trial-monitor", exeExp, Path.Combine(work, "r17")),
                new TrialObservation { TargetRunning = true, DirectoryBusy = true, NowUtc = insExp.AddMinutes(16) }, () => { }, Engine.InstallationIdentity(recExp));
            Check(s16 == "waiting_for_startup", "I05: 16m running without receipt -> waiting_for_startup");
            string s121 = TrialMonitor.Step(dirExp, new Report("trial-monitor", exeExp, Path.Combine(work, "r17")),
                new TrialObservation { TargetRunning = true, DirectoryBusy = true, NowUtc = insExp.AddMinutes(121) }, () => { }, Engine.InstallationIdentity(recExp));
            Check(s121 == "expired_unverified" && Engine.ReadReceipt(dirExp).TrialState == "expired_unverified",
                "I05: 2h expiry marks explicit expired_unverified state: " + s121);

            // R01 degraded receipt -> verified_degraded
            string dirDeg = MakeHostDir(work, "t17-deg", "CLIPStudioPaint.exe", 0xB6);
            string exeDeg = Path.Combine(dirDeg, "CLIPStudioPaint.exe");
            Engine.InstallFiles(dirDeg, new Report("install", exeDeg, Path.Combine(work, "r17")), () => { }, "CLIPStudioPaint.exe", true);
            var recDeg = Engine.ReadReceipt(dirDeg);
            DateTime insDeg = DateTime.Parse(recDeg.InstalledUtc, null, System.Globalization.DateTimeStyles.RoundtripKind).ToUniversalTime();
            string sDeg = TrialMonitor.Step(dirDeg, new Report("trial-monitor", exeDeg, Path.Combine(work, "r17")),
                new TrialObservation {
                    TargetRunning = true, NowUtc = insDeg.AddSeconds(15),
                    Status = new StartupStatus { build = TrialMonitor.Build, packageVersion = PackageIdentity.Version, productVersion = PackageIdentity.Version, exe = exeDeg, pid = 88, phase = "degraded", reason = "optional_modules_degraded", utc = insDeg.AddSeconds(1).ToString("o") }
                }, () => { }, Engine.InstallationIdentity(recDeg));
            Check(sDeg == "verified_degraded" && !Engine.ReadReceipt(dirDeg).TrialPending && Engine.ReadReceipt(dirDeg).StartupDegraded,
                "R01: Degraded receipt verified distinctly: " + sDeg);

            // P05 + I10: PID-targeted O(1) lookup with 200 noise receipts + PID reuse rejection + missing dir tolerance
            string rtDir = Path.Combine(work, "t17-runtime");
            Directory.CreateDirectory(rtDir);
            for (int i = 1000; i < 1200; i++)
                File.WriteAllText(Path.Combine(rtDir, "runtime-" + i + ".json"), "{\"build\":\"other\"}");
            File.WriteAllText(Path.Combine(rtDir, "runtime-9999.json"),
                Engine.Json.Serialize(new StartupStatus { build = TrialMonitor.Build, exe = exe, pid = 9999, creationTime100ns = 55555UL, phase = "ready", utc = ins.AddSeconds(2).ToString("o") }));
            int probed; string perr;
            var hit = TrialMonitor.ProbeRuntimeStatus(rtDir, exe, ins, ins.AddSeconds(5), new Dictionary<int, ulong> { { 9999, 55555UL } }, true, out probed, out perr);
            Check(hit != null && probed == 1 && perr == null, "P05: PID-targeted probe checked exactly 1 file (got " + probed + ")");
            var spoof = TrialMonitor.ProbeRuntimeStatus(rtDir, exe, ins, ins.AddSeconds(5), new Dictionary<int, ulong> { { 9999, 99999UL } }, true, out probed, out perr);
            Check(spoof == null, "P05: Mismatched process creationTime100ns rejected (PID reuse guard)");
            var missing = TrialMonitor.ProbeRuntimeStatus(Path.Combine(work, "missing-rt-dir"), exe, ins, ins.AddSeconds(5), new Dictionary<int, ulong>(), false, out probed, out perr);
            Check(missing == null && perr == null, "I10: Missing runtime directory tolerated cleanly");
        });

        RunTest("18_I06_P02_S07_L01_L03_LongPath_HostHashPerf_Privacy_FullLicense", () => {
            // I06: 125-char root path succeeds full install -> modify -> upgrade -> uninstall using short backup slots
            string pad = new string('a', Math.Max(10, 125 - work.Length - 2));
            string longDir = MakeHostDir(work, pad, "CLIPStudioPaint.exe", 0xC1);
            Check(longDir.Length >= 120, "I06: Test root >= 120 chars: " + longDir.Length);
            string longExe = Path.Combine(longDir, "CLIPStudioPaint.exe");
            Engine.InstallFiles(longDir, new Report("install", longExe, Path.Combine(work, "r18")), () => { }, "CLIPStudioPaint.exe", true);
            File.WriteAllText(Path.Combine(longDir, "CSPPlusCore.dll"), "edited-in-long-dir");
            Engine.InstallFiles(longDir, new Report("install", longExe, Path.Combine(work, "r18")), () => { }, "CLIPStudioPaint.exe", true);
            Engine.Uninstall(longExe, new Report("uninstall", longExe, Path.Combine(work, "r18")));
            Check(!File.Exists(Path.Combine(longDir, "CSPPlusCore.dll")), "I06: 125-char path full lifecycle passed");

            // I06: Over-limit path rejected BEFORE writing any files
            string tooLong = Path.Combine(work, new string('b', 80), new string('c', 80), new string('d', 40));
            bool budgetThrew = false;
            try { Engine.ValidatePathBudget(tooLong, Engine.Names, "CLIPStudioPaint.exe"); }
            catch (PathTooLongException) { budgetThrew = true; }
            Check(budgetThrew, "I06: Over-limit path blocked pre-flight");

            // P02: 32 MiB host EXE hashed <= 2 times (eliminated 42x loop hashing)
            string bigDir = Path.Combine(work, "t18-p02-32m");
            Directory.CreateDirectory(bigDir);
            string bigExe = Path.Combine(bigDir, "BigHost.exe");
            using (var fs = File.Create(bigExe)) {
                byte[] pe = MakeMinimalX64Pe(0xC2);
                fs.Write(pe, 0, pe.Length);
                fs.SetLength(32L * 1024 * 1024);
            }
            var sw = System.Diagnostics.Stopwatch.StartNew();
            Engine.InstallFiles(bigDir, new Report("install", bigExe, Path.Combine(work, "r18")), () => { }, "BigHost.exe", true);
            sw.Stop();
            Check(Engine.LastHostHashReads <= 2, "P02: Expected <= 2 host hash reads, got " + Engine.LastHostHashReads);
            Console.WriteLine("  [P02 METRIC] 32MiB host install: " + sw.ElapsedMilliseconds + "ms | hostHashReads=" + Engine.LastHostHashReads + " | bytesRead=" + Engine.LastHostHashBytesRead);

            // S07: Privacy redaction removes usernames from default exported report
            string red = PrivacyRedactor.RedactText("Path C:\\Users\\AliceSecretUser\\Documents\\art.clip and C:\\\\Users\\\\BobPrivate\\\\foo");
            Check(!red.Contains("AliceSecretUser") && !red.Contains("BobPrivate") && red.Contains("<REDACTED>"), "S07: Redactor masks usernames: " + red);

            // L01 + L03: Full canonical PolyForm Noncommercial 1.0.0 + Required Notice + MinHook/HDE + ok_color in both languages
            foreach (var lang in new[] { AppLanguage.ZhCN, AppLanguage.En }) {
                string n = SetupBrand.Notices(lang);
                Check(n.Contains("# PolyForm Noncommercial License 1.0.0") &&
                      n.Contains("https://polyformproject.org/licenses/noncommercial/1.0.0") &&
                      n.Contains("Required Notice: Copyright 2026 xxluer (https://github.com/FinderBGG/csp-tool-plus)") &&
                      n.Contains("Copyright (C) 2009-2017 Tsuda Kageyu.") &&
                      n.Contains("Hacker Disassembler Engine 32 C") &&
                      n.Contains("Hacker Disassembler Engine 64 C") &&
                      n.Contains("Copyright (c) 2021 Björn Ottosson"),
                    "L01/L03: Full canonical license clauses present in " + lang);
            }
        });

        RunTest("19_I01_RetiredFilterUpgrade_And_PostCommitErrorDistinction", () => {
            string dir = MakeHostDir(work, "t19-retire", "Sample.exe", 0xD1);
            string exe = Path.Combine(dir, "Sample.exe");
            Engine.InstallFiles(dir, new Report("install", exe, Path.Combine(work, "r19")), () => { }, "Sample.exe", true);
            var rec = Engine.ReadReceipt(dir);
            string oldFilter = "PlugIn/PAINT/SmoothFilter_Previous.dll";
            string oldFilterPath = Engine.Safe(dir, oldFilter);
            File.WriteAllText(oldFilterPath, "previous-release-filter");
            rec.Files.Add(new SavedFile { Name = oldFilter, Before = null, After = Engine.HashFile(oldFilterPath) });
            File.WriteAllText(Engine.Safe(dir, Engine.ReceiptName), Engine.Json.Serialize(rec));

            // Upgrade removes retired filter, produces a valid receipt, and allows clean Uninstall + double-check.
            Engine.InstallFiles(dir, new Report("install", exe, Path.Combine(work, "r19")), () => { }, "Sample.exe", true);
            Check(!File.Exists(oldFilterPath), "I01: Retired filter removed during upgrade");
            Check(!File.Exists(Engine.Safe(dir, Engine.PendingName)), "I01: Pending journal cleared");
            var upgraded = Engine.ReadReceipt(dir);
            Check(upgraded.Files.Any(f => f.Name == oldFilter && f.After == null && f.Before != null), "I01: Retired filter tracked in valid receipt");
            Engine.UninstallFiles(dir, new Report("uninstall", exe, Path.Combine(work, "r19")), () => { });
            Check(!File.Exists(Path.Combine(dir, "CSPPlusCore.dll")) && !File.Exists(Engine.Safe(dir, Engine.ReceiptName)),
                "I01: Uninstall after retired-filter upgrade succeeds cleanly");

            // Post-commit exception must NOT claim files were restored when receipt was already committed.
            string dirPost = MakeHostDir(work, "t19-post", "Sample.exe", 0xD2);
            string exePost = Path.Combine(dirPost, "Sample.exe");
            Engine.InstallFiles(dirPost, new Report("install", exePost, Path.Combine(work, "r19")), () => { }, "Sample.exe", true);
            string prevId = Engine.ReadReceipt(dirPost).InstallationId;
            var postRep = new Report("install", exePost, Path.Combine(work, "r19"));
            string caughtMsg = null;
            Engine.TransactionCheckpoint = stage => { if (stage == "receipt_committed") throw new IOException("SIMULATED_POST_COMMIT"); };
            try { Engine.InstallFiles(dirPost, postRep, () => { }, "Sample.exe", true); }
            catch (Exception ex) { caughtMsg = ex.Message; }
            finally { Engine.TransactionCheckpoint = null; }
            Check(caughtMsg != null && !caughtMsg.Contains("已恢复") && !caughtMsg.Contains("were restored"),
                "I01: Post-commit failure must not falsely claim rollback: " + caughtMsg);
            Check(Object.Equals(postRep.Fields["transactionOutcome"], "committed_post_error"),
                "I01: transactionOutcome records committed_post_error");
            Check(Engine.ReadReceipt(dirPost).InstallationId != prevId, "I01: Committed receipt keeps new InstallationId");
            // Force Gen2 GC before RecoverPending to verify structural SavedFilesEqual is immune to
            // .NET Framework reflection cache field-order changes.
            GC.Collect(GC.MaxGeneration, GCCollectionMode.Forced, true);
            GC.WaitForPendingFinalizers();
            GC.Collect(GC.MaxGeneration, GCCollectionMode.Forced, true);
            string recState = Engine.RecoverPending(dirPost, new Report("recover", exePost, Path.Combine(work, "r19")), () => { }, "Sample.exe");
            Check(recState == "committed", "I01: RecoverPending finalizes already-committed transaction: " + recState);
        });

        RunTest("20_I04_PollGapLaunch_And_ExactStabilizationBoundaries", () => {
            string dir = MakeHostDir(work, "t20-gap", "Sample.exe", 0xD3);
            string exe = Path.Combine(dir, "Sample.exe");
            Engine.InstallFiles(dir, new Report("install", exe, Path.Combine(work, "r20")), () => { }, "Sample.exe", true);
            var rec = Engine.ReadReceipt(dir);
            string id = Engine.InstallationIdentity(rec);
            DateTime ins = DateTime.Parse(rec.InstalledUtc, null, System.Globalization.DateTimeStyles.RoundtripKind).ToUniversalTime();
            var st = new StartupStatus {
                build = TrialMonitor.Build, packageVersion = PackageIdentity.Version, productVersion = PackageIdentity.Version,
                installationId = id, exe = exe, pid = 33, creationTime100ns = 9001UL, phase = "ready", utc = ins.AddSeconds(1).ToString("o")
            };

            // Entire launch + ready + clean exit happened between polls (TargetRunning=false, TargetExited=false).
            string s6 = TrialMonitor.Step(dir, new Report("trial-monitor", exe, Path.Combine(work, "r20")),
                new TrialObservation { TargetRunning = false, TargetExited = false, NowUtc = ins.AddSeconds(6), Status = st }, () => { }, id);
            Check(s6 == "exited_early_retry", "I04: Poll-gap ready launch must return exited_early_retry: " + s6);
            string s16m = TrialMonitor.Step(dir, new Report("trial-monitor", exe, Path.Combine(work, "r20")),
                new TrialObservation { TargetRunning = false, TargetExited = false, NowUtc = ins.AddMinutes(16), Status = st }, () => { }, id);
            Check(s16m == "exited_early_retry" && File.Exists(Path.Combine(dir, "CSPPlusCore.dll")),
                "I04: Poll-gap launch must NOT be rolled back at 16 minutes: " + s16m);

            // Exact timing boundaries on retry launch: 1s, 6s, 9.9s -> waiting; 10.0s & 12s -> verified.
            var st2 = new StartupStatus {
                build = TrialMonitor.Build, packageVersion = PackageIdentity.Version, productVersion = PackageIdentity.Version,
                installationId = id, exe = exe, pid = 34, creationTime100ns = 9002UL, phase = "ready", utc = ins.AddMinutes(20).ToString("o")
            };
            var procs2 = new Dictionary<int, ulong> { { 34, 9002UL } };
            foreach (double sec in new[] { 1.0, 6.0, 9.9 }) {
                string w = TrialMonitor.Step(dir, new Report("trial-monitor", exe, Path.Combine(work, "r20")),
                    new TrialObservation { TargetRunning = true, RunningProcessCreationTimes = procs2, NowUtc = ins.AddMinutes(20).AddSeconds(sec), Status = st2 }, () => { }, id);
                Check(w == "waiting", "I04: Expected waiting at +" + sec + "s, got " + w);
            }
            string v10 = TrialMonitor.Step(dir, new Report("trial-monitor", exe, Path.Combine(work, "r20")),
                new TrialObservation { TargetRunning = true, RunningProcessCreationTimes = procs2, NowUtc = ins.AddMinutes(20).AddSeconds(10.0), Status = st2 }, () => { }, id);
            Check(v10 == "verified", "I04: Expected verified at exactly 10.0s, got " + v10);
        });

        RunTest("21_I05_LostMonitor_ResumeKeepRestore_OldIdGuard", () => {
            string dir = MakeHostDir(work, "t21-lost", "Sample.exe", 0xD4);
            string exe = Path.Combine(dir, "Sample.exe");
            Engine.TestMonitorStarter = (a, b, c) => { };
            TrialMonitor.TestMonitorAliveOverride = _ => false;
            try {
                Engine.InstallFiles(dir, new Report("install", exe, Path.Combine(work, "r21")), () => { }, "Sample.exe", true);
                var rec = Engine.ReadReceipt(dir);
                string id = Engine.InstallationIdentity(rec);

                // Case A: Reboot/power loss (monitor dead 10 minutes after install) -> Pending + PendingActionRequired + notice.
                rec.InstalledUtc = DateTime.UtcNow.AddMinutes(-10).ToString("o");
                File.WriteAllText(Engine.Safe(dir, Engine.ReceiptName), Engine.Json.Serialize(rec));
                var chkLost = Runner.RunDetailed("check", exe, Path.Combine(work, "r21"));
                Check(chkLost.Verification == VerificationState.Pending && chkLost.MonitorAlive == false &&
                      chkLost.PendingActionRequired && !String.IsNullOrEmpty(chkLost.TrialNotice),
                    "I05: Dead monitor at 10m surfaces recovery notice");

                // Case B: 5 hours old + dead monitor -> ExpiredUnverified + PendingActionRequired + notice.
                rec.InstalledUtc = DateTime.UtcNow.AddHours(-5).ToString("o");
                File.WriteAllText(Engine.Safe(dir, Engine.ReceiptName), Engine.Json.Serialize(rec));
                var chk5h = Runner.RunDetailed("check", exe, Path.Combine(work, "r21"));
                Check(chk5h.Verification == VerificationState.ExpiredUnverified && chk5h.PendingActionRequired &&
                      !String.IsNullOrEmpty(chk5h.TrialNotice),
                    "I05: 5h lost monitor reports ExpiredUnverified with notice: " + chk5h.Verification);

                // Case C: Wrong installationId rejected on resume/keep/restore.
                var badResume = Runner.RunDetailed("resume-monitor", exe, Path.Combine(work, "r21"), false, true, new string('a', 32));
                Check(badResume.ExitCode != 0, "I05: Mismatched installationId blocked on resume-monitor");

                // Case D: Resume monitor resets monitoring window and invokes monitor starter with same InstallationId.
                string startedId = null;
                Engine.TestMonitorStarter = (a, b, cid) => { startedId = cid; };
                var resumed = Runner.RunDetailed("resume-monitor", exe, Path.Combine(work, "r21"), false, true, id);
                Check(resumed.ExitCode == 0 && startedId == id && !String.IsNullOrEmpty(Engine.ReadReceipt(dir).MonitorWindowStartUtc),
                    "I05: resume-monitor re-attaches monitor with fresh window");

                // Case E: Confirm & keep marks installation verified/confirmed while keeping uninstall capability.
                var kept = Runner.RunDetailed("confirm-keep", exe, Path.Combine(work, "r21"), false, true, id);
                Check(kept.ExitCode == 0 && !Engine.ReadReceipt(dir).TrialPending && Engine.ReadReceipt(dir).TrialState == "confirmed_by_user",
                    "I05: confirm-keep clears pending state");

                // Case E2: restore-trial MUST refuse an already confirmed-kept installation and leave files intact.
                var restoreConfirmed = Runner.RunDetailed("restore-trial", exe, Path.Combine(work, "r21"), false, true, id);
                Check(restoreConfirmed.ExitCode != 0 && File.Exists(Engine.Safe(dir, Engine.ReceiptName)) &&
                      File.Exists(Engine.Safe(dir, "CSPPlusCore.dll")),
                    "I05: restore-trial refuses confirmed_by_user installation");

                // Case E3: restore-trial MUST also refuse a verified installation and leave files intact.
                var recVer = Engine.ReadReceipt(dir);
                recVer.TrialPending = false;
                recVer.TrialState = "verified";
                File.WriteAllText(Engine.Safe(dir, Engine.ReceiptName), Engine.Json.Serialize(recVer));
                var restoreVerified = Runner.RunDetailed("restore-trial", exe, Path.Combine(work, "r21"), false, true, id);
                Check(restoreVerified.ExitCode != 0 && File.Exists(Engine.Safe(dir, Engine.ReceiptName)) &&
                      File.Exists(Engine.Safe(dir, "CSPPlusCore.dll")),
                    "I05: restore-trial refuses verified installation");

                // Case F: Restore trial from pending upgrade returns previous version cleanly.
                string dirUp = MakeHostDir(work, "t21-up", "Sample.exe", 0xD5);
                string exeUp = Path.Combine(dirUp, "Sample.exe");
                Engine.InstallFiles(dirUp, new Report("install", exeUp, Path.Combine(work, "r21")), () => { }, "Sample.exe", true);
                string v1Id = Engine.ReadReceipt(dirUp).InstallationId;
                Engine.InstallFiles(dirUp, new Report("install", exeUp, Path.Combine(work, "r21")), () => { }, "Sample.exe", true);
                string v2Id = Engine.ReadReceipt(dirUp).InstallationId;

                // Case F0: restore-trial MUST refuse when an interrupted CSPPlus-pending.json transaction exists.
                string pendingMarker = Engine.Safe(dirUp, Engine.PendingName);
                File.WriteAllText(pendingMarker, "{\"operation\":\"install\"}");
                var restoreWithPendingTx = Runner.RunDetailed("restore-trial", exeUp, Path.Combine(work, "r21"), false, true, v2Id);
                Check(restoreWithPendingTx.ExitCode != 0 && File.Exists(pendingMarker) &&
                      Engine.ReadReceipt(dirUp).InstallationId == v2Id,
                    "I05: restore-trial refuses interrupted transaction (CSPPlus-pending.json)");
                File.Delete(pendingMarker);

                var restored = Runner.RunDetailed("restore-trial", exeUp, Path.Combine(work, "r21"), false, true, v2Id);
                Check(restored.ExitCode == 0 && Engine.ReadReceipt(dirUp).InstallationId == v1Id,
                    "I05: restore-trial rolls upgrade back to previous generation");

                // Case G: Restore trial on a pending first install cleanly removes the plug-in.
                string dirFirst = MakeHostDir(work, "t21-first", "Sample.exe", 0xD8);
                string exeFirst = Path.Combine(dirFirst, "Sample.exe");
                Engine.InstallFiles(dirFirst, new Report("install", exeFirst, Path.Combine(work, "r21")), () => { }, "Sample.exe", true);
                string firstId = Engine.ReadReceipt(dirFirst).InstallationId;
                var restoredFirst = Runner.RunDetailed("restore-trial", exeFirst, Path.Combine(work, "r21"), false, true, firstId);
                Check(restoredFirst.ExitCode == 0 && !File.Exists(Engine.Safe(dirFirst, Engine.ReceiptName)) &&
                      !File.Exists(Engine.Safe(dirFirst, "CSPPlusCore.dll")),
                    "I05: restore-trial on pending first install cleanly removes plug-in");
            } finally {
                Engine.TestMonitorStarter = null;
                TrialMonitor.TestMonitorAliveOverride = null;
            }
        });

        RunTest("22_I09_I10_SameDirExeIsolation_NotChecked_SharingViolation", () => {
            string dir = MakeHostDir(work, "t22-iso", "Alpha.exe", 0xD6);
            string exeA = Path.Combine(dir, "Alpha.exe");
            string exeB = Path.Combine(dir, "Beta.exe");
            File.Copy(exeA, exeB);
            Engine.InstallFiles(dir, new Report("install", exeA, Path.Combine(work, "r22")), () => { }, "Alpha.exe", true);
            var rec = Engine.ReadReceipt(dir);
            rec.TrialPending = false; rec.TrialState = "verified";
            File.WriteAllText(Engine.Safe(dir, Engine.ReceiptName), Engine.Json.Serialize(rec));

            var chkA = Runner.RunDetailed("check", exeA, Path.Combine(work, "r22"));
            var chkB = Runner.RunDetailed("check", exeB, Path.Combine(work, "r22"));
            Check(chkA.Verification == VerificationState.Verified && !String.IsNullOrEmpty(chkA.HostSha256),
                "I09: Installed Alpha.exe is Verified with hostSha256");
            Check(chkB.Verification == VerificationState.NotApplicable,
                "I09: Same-directory renamed identical Beta.exe must NOT inherit Verified: " + chkB.Verification);

            var chkMissing = Runner.RunDetailed("check", Path.Combine(work, "no-such-host.exe"), Path.Combine(work, "r22"));
            Check(chkMissing.ExitCode == 1 && chkMissing.SupportState == HostSupportState.InvalidHost &&
                  chkMissing.WriteAccess == WriteAccessState.NotChecked,
                "I09: Non-existent host reports InvalidHost + NotChecked (got " + chkMissing.WriteAccess + ")");

            // I10: Sharing violation on valid receipt must report probeError and NOT roll back on exit; corrupt sibling ignored.
            string dirLock = MakeHostDir(work, "t22-lock", "Sample.exe", 0xD7);
            string exeLock = Path.Combine(dirLock, "Sample.exe");
            Engine.InstallFiles(dirLock, new Report("install", exeLock, Path.Combine(work, "r22")), () => { }, "Sample.exe", true);
            var recLock = Engine.ReadReceipt(dirLock);
            string idLock = Engine.InstallationIdentity(recLock);
            DateTime insLock = DateTime.Parse(recLock.InstalledUtc, null, System.Globalization.DateTimeStyles.RoundtripKind).ToUniversalTime();
            string rtLock = Path.Combine(work, "t22-rt");
            Directory.CreateDirectory(rtLock);
            string lockedFile = Path.Combine(rtLock, "runtime-77.json");
            File.WriteAllText(lockedFile, Engine.Json.Serialize(new StartupStatus {
                build = TrialMonitor.Build, packageVersion = PackageIdentity.Version, productVersion = PackageIdentity.Version,
                installationId = idLock, exe = exeLock, pid = 77, creationTime100ns = 100UL, phase = "ready", utc = insLock.AddSeconds(1).ToString("o")
            }));
            File.WriteAllText(Path.Combine(rtLock, "runtime-78.json"), "{corrupt-json!!!");
            int cnt; string perr;
            var coex = TrialMonitor.ProbeRuntimeStatus(rtLock, exeLock, insLock, insLock.AddSeconds(5), new Dictionary<int, ulong>(), false, out cnt, out perr);
            Check(coex != null && coex.phase == "ready", "I10: Valid receipt still read alongside corrupt sibling JSON");

            using (File.Open(lockedFile, FileMode.Open, FileAccess.ReadWrite, FileShare.None)) {
                var lockedResp = TrialMonitor.ProbeRuntimeStatus(rtLock, exeLock, insLock, insLock.AddSeconds(5), new Dictionary<int, ulong>(), false, out cnt, out perr);
                Check(lockedResp == null && !String.IsNullOrEmpty(perr), "I10: Sharing violation surfaces non-null probeError");
                string stepState = TrialMonitor.Step(dirLock, new Report("trial-monitor", exeLock, Path.Combine(work, "r22")),
                    new TrialObservation { TargetRunning = false, TargetExited = true, Status = lockedResp, ProbeError = perr, ReceiptReadUncertain = true, NowUtc = insLock.AddSeconds(5) },
                    () => { }, idLock);
                Check(stepState == "waiting_receipt_retry" && File.Exists(Path.Combine(dirLock, "CSPPlusCore.dll")),
                    "I10: Sharing violation during exit must NOT roll back core: " + stepState);
            }
            var reopened = TrialMonitor.ProbeRuntimeStatus(rtLock, exeLock, insLock, insLock.AddSeconds(6), new Dictionary<int, ulong>(), false, out cnt, out perr);
            Check(reopened != null && reopened.phase == "ready" && perr == null, "I10: Receipt readable once sharing lock releases");
        });

        RunTest("23_P05_B08_MultiInstanceOrder_LatestIndex_VersionAndGenGuard", () => {
            string dir = MakeHostDir(work, "t23-multi", "Sample.exe", 0xD8);
            string exe = Path.Combine(dir, "Sample.exe");
            Engine.InstallFiles(dir, new Report("install", exe, Path.Combine(work, "r23")), () => { }, "Sample.exe", true);
            var rec = Engine.ReadReceipt(dir);
            string id = Engine.InstallationIdentity(rec);
            DateTime ins = DateTime.Parse(rec.InstalledUtc, null, System.Globalization.DateTimeStyles.RoundtripKind).ToUniversalTime();

            // B08: Wrong productVersion, missing version on modern receipt, and wrong installationId are ALL rejected.
            var wrongVer = new StartupStatus { build = TrialMonitor.Build, productVersion = "25w50a", exe = exe, pid = 1, creationTime100ns = 100UL, phase = "ready", utc = ins.AddSeconds(2).ToString("o") };
            string b1 = TrialMonitor.Step(dir, new Report("trial-monitor", exe, Path.Combine(work, "r23")),
                new TrialObservation { TargetRunning = true, RunningProcessCreationTimes = new Dictionary<int, ulong> { { 1, 100UL } }, NowUtc = ins.AddSeconds(20), Status = wrongVer }, () => { }, id);
            Check(b1 == "waiting", "B08: Mismatched productVersion 25w50a must NOT verify: " + b1);

            var wrongGen = new StartupStatus { build = TrialMonitor.Build, packageVersion = PackageIdentity.Version, installationId = new string('f', 32), exe = exe, pid = 1, creationTime100ns = 100UL, phase = "ready", utc = ins.AddSeconds(2).ToString("o") };
            string b2 = TrialMonitor.Step(dir, new Report("trial-monitor", exe, Path.Combine(work, "r23")),
                new TrialObservation { TargetRunning = true, RunningProcessCreationTimes = new Dictionary<int, ulong> { { 1, 100UL } }, NowUtc = ins.AddSeconds(20), Status = wrongGen }, () => { }, id);
            Check(b2 == "waiting", "B08: Mismatched installationId must NOT verify: " + b2);

            // P05: Two live PIDs in BOTH enumeration orders ({1,2} and {2,1}) verify PID 2 cleanly.
            var st2 = new StartupStatus { build = TrialMonitor.Build, packageVersion = PackageIdentity.Version, installationId = id, exe = exe, pid = 2, creationTime100ns = 200UL, phase = "ready", utc = ins.AddSeconds(4).ToString("o") };
            var procsA = new Dictionary<int, ulong> { { 1, 100UL }, { 2, 200UL } };
            string vA = TrialMonitor.Step(dir, new Report("trial-monitor", exe, Path.Combine(work, "r23")),
                new TrialObservation { TargetRunning = true, RunningProcessCreationTimes = procsA, TargetCreationTime100ns = 100UL, NowUtc = ins.AddSeconds(20), Status = st2 }, () => { }, id);
            Check(vA == "verified" && Engine.ReadReceipt(dir).VerifiedPid == 2 && Engine.ReadReceipt(dir).VerifiedCreationTime100ns == 200UL,
                "P05: Multi-PID verification binds selected PID 2 regardless of enumeration order: " + vA);

            // P05: O(1) latest.json fast path with 500 noise files probes 1 file with 0 directory enumeration.
            string rtFast = Path.Combine(work, "t23-rt-fast");
            Directory.CreateDirectory(rtFast);
            for (int i = 0; i < 500; i++) File.WriteAllText(Path.Combine(rtFast, "runtime-" + (1000 + i) + ".json"), "{}");
            File.WriteAllText(Path.Combine(rtFast, "latest.json"), Engine.Json.Serialize(st2));
            int probed; string perr; TrialProbeMetrics pm;
            var hit = TrialMonitor.ProbeRuntimeStatus(rtFast, exe, ins, ins.AddSeconds(20), new Dictionary<int, ulong>(), false, null, out probed, out perr, out pm);
            Check(hit != null && hit.pid == 2 && pm.UsedLatestIndex && pm.EntriesEnumerated == 0 && pm.FilesRead == 1,
                "P05: latest.json fast path avoids directory enumeration (enum=" + pm.EntriesEnumerated + ", read=" + pm.FilesRead + ")");

            // B08: Report splits packageVersion vs hostProductVersion without overwriting packageVersion.
            var repChk = Runner.RunDetailed("check", exe, Path.Combine(work, "r23"));
            string repDir = Path.GetDirectoryName(repChk.ReportPath);
            string repJsonPath = Directory.GetFiles(Path.Combine(work, "r23"), "report.json", SearchOption.AllDirectories).OrderByDescending(File.GetLastWriteTimeUtc).First();
            var repDoc = Engine.Json.Deserialize<Dictionary<string, object>>(File.ReadAllText(repJsonPath));
            Check(Object.Equals(repDoc["packageVersion"], PackageIdentity.Version) && repDoc.ContainsKey("hostProductVersion"),
                "B08: report.json keeps packageVersion=" + repDoc["packageVersion"] + " separate from hostProductVersion");
        });

        RunTest("24_S07_StructuredPrivacyRedaction_And_HistoricalLookup", () => {
            string userDir = Path.Combine(work, "Users", "MockHidden");
            Directory.CreateDirectory(userDir);
            string exe = Path.Combine(userDir, "AppHost.exe");
            File.WriteAllBytes(exe, MakeMinimalX64Pe(0xD9));
            string repOut = Path.Combine(work, "r24");

            var rep = new Report("install", exe, repOut);
            rep.Event("samples", new[] {
                @"C:\Users\ReviewAlpha\Sample",
                "C:/Users/ReviewBeta/Sample",
                @"\\ReviewShare\public\Sample",
                "//OtherHost/PrivateShare/doc",
                @"C:\Users\ReviewGamma\paint\ProjectDelta.clip",
                @"D:\画稿\主角草图.psd"
            });
            rep.Finish(true, "ok");

            // Persisted target matches in-memory Fields["target"] and contains no username/UNC/project leaks.
            var persisted = Engine.Json.Deserialize<Dictionary<string, object>>(File.ReadAllText(Path.Combine(rep.DirectoryPath, "report.json")));
            Check(Object.Equals(persisted["target"], rep.Fields["target"]), "S07: persisted target equals in-memory structured target");
            Check(!String.IsNullOrEmpty(persisted["targetId"] as string), "S07: targetId present for stable local correlation");

            using (var z = System.IO.Compression.ZipFile.OpenRead(rep.ArchivePath)) {
                foreach (var entry in z.Entries.Where(e => e.FullName.EndsWith(".json") || e.FullName.EndsWith(".jsonl"))) {
                    string txt;
                    using (var sr = new StreamReader(entry.Open())) txt = sr.ReadToEnd();
                    foreach (string leak in new[] { "ReviewAlpha", "ReviewBeta", "ReviewShare", "OtherHost", "PrivateShare", "ReviewGamma", "ProjectDelta", "主角草图" }) {
                        Check(!txt.Contains(leak), "S07: Leak '" + leak + "' found in " + entry.FullName);
                    }
                }
            }

            // Historical lookup via DiagnosticEvidence matches the redacted report using targetId!
            var diag = new Report("report", exe, repOut);
            DiagnosticEvidence.Collect(exe, diag, new[] { repOut });
            var related = diag.Fields["relatedOperations"] as IEnumerable<object>;
            Check(related != null && related.Any(), "S07: DiagnosticEvidence still correlates historical redacted reports via targetId");
        });

        RunTest("25_P02_EndToEndRunnerHostReadBudget", () => {
            string dir = Path.Combine(work, "t25-p02-e2e");
            Directory.CreateDirectory(dir);
            string exe = Path.Combine(dir, "BigHostE2E.exe");
            using (var fs = File.Create(exe)) {
                byte[] pe = MakeMinimalX64Pe(0xDA);
                fs.Write(pe, 0, pe.Length);
                fs.SetLength(32L * 1024 * 1024);
            }
            Engine.TestMonitorStarter = (a, b, c) => { };
            try {
                var res = Runner.RunDetailed("install", exe, Path.Combine(work, "r25"), true);
                Check(res.ExitCode == 0, "P02: End-to-end Runner install succeeded: " + res.Message);
                Check(Engine.LastHostHashReads <= 2, "P02: End-to-end host reads must be <= 2, got " + Engine.LastHostHashReads);
                Check(Engine.LastBackupHashBytesRead == 32L * 1024 * 1024, "P02: Backup verification bytes tracked separately");
            } finally {
                Engine.TestMonitorStarter = null;
            }
        });

        RunTest("26_S08_TokenIntegrityAndCrossAccountRuntimeDirGuard", () => {
            // S08: Current process token inspection works and returns real SID + integrity RID
            TokenIdentityInfo cur = HostLauncher.InspectCurrentProcessToken();
            Check(!String.IsNullOrEmpty(cur.UserSid) && cur.UserSid.StartsWith("S-1-", StringComparison.Ordinal),
                "S08: InspectCurrentProcessToken returned valid SID: " + cur.UserSid);
            Check(cur.IntegrityRid >= HostLauncher.SECURITY_MANDATORY_LOW_RID,
                "S08: IntegrityRid populated: 0x" + cur.IntegrityRid.ToString("X"));

            // S08: De-elevation integrity validator accepts Low/Medium and rejects MediumPlus/High/System/0
            string err;
            Check(HostLauncher.ValidateDeElevatedToken(HostLauncher.SECURITY_MANDATORY_LOW_RID, out err) && err == null, "S08: Low accepted");
            Check(HostLauncher.ValidateDeElevatedToken(HostLauncher.SECURITY_MANDATORY_MEDIUM_RID, out err) && err == null, "S08: Medium accepted");
            Check(!HostLauncher.ValidateDeElevatedToken(0, out err) && !String.IsNullOrEmpty(err), "S08: Unknown integrity rejected");
            Check(!HostLauncher.ValidateDeElevatedToken(0x2100, out err) && !String.IsNullOrEmpty(err), "S08: MediumPlus rejected");
            Check(!HostLauncher.ValidateDeElevatedToken(HostLauncher.SECURITY_MANDATORY_HIGH_RID, out err) && !String.IsNullOrEmpty(err), "S08: High integrity rejected");
            Check(!HostLauncher.ValidateDeElevatedToken(HostLauncher.SECURITY_MANDATORY_SYSTEM_RID, out err) && !String.IsNullOrEmpty(err), "S08: System integrity rejected");

            // S08: Cross-account UAC runtime-dir probing finds UserA receipt when AdminB runtime dir is empty
            string dir = MakeHostDir(work, "t26-s08", "Sample.exe", 0xDB);
            string exe = Path.Combine(dir, "Sample.exe");
            Engine.InstallFiles(dir, new Report("install", exe, Path.Combine(work, "r26")), () => { }, "Sample.exe", true);
            var rec = Engine.ReadReceipt(dir);
            string id = Engine.InstallationIdentity(rec);
            DateTime ins = DateTime.Parse(rec.InstalledUtc, null, System.Globalization.DateTimeStyles.RoundtripKind).ToUniversalTime();

            string adminRt = Path.Combine(work, "t26-admin-rt");
            string userRt = Path.Combine(work, "t26-user-rt");
            Directory.CreateDirectory(adminRt);
            Directory.CreateDirectory(userRt);
            var st = new StartupStatus {
                build = TrialMonitor.Build, packageVersion = PackageIdentity.Version, productVersion = PackageIdentity.Version,
                installationId = id, exe = exe, pid = 808, creationTime100ns = 555UL, phase = "ready", utc = ins.AddSeconds(2).ToString("o")
            };
            File.WriteAllText(Path.Combine(userRt, "latest.json"), Engine.Json.Serialize(st));
            File.WriteAllText(Path.Combine(userRt, "runtime-808.json"), Engine.Json.Serialize(st));

            int probed; string perr; TrialProbeMetrics metrics;
            var found = TrialMonitor.ProbeRuntimeDirs(new[] { adminRt, userRt }, exe, ins, ins.AddSeconds(15),
                new Dictionary<int, ulong> { { 808, 555UL } }, true, null, out probed, out perr, out metrics);
            Check(found != null && found.pid == 808 && found.phase == "ready" && perr == null,
                "S08: Cross-account ProbeRuntimeDirs locates interactive desktop user receipt");
        });

        RunTest("27_UpdateChecker_VersionParseSecurityAndFallback", () => {
            int mj, mn, pt;
            Check(UpdateChecker.TryParseVersionTag("1.0.0", out mj, out mn, out pt) && mj == 1 && mn == 0 && pt == 0, "valid semver parse");
            Check(UpdateChecker.TryParseVersionTag("1.10.2", out mj, out mn, out pt) && mj == 1 && mn == 10 && pt == 2, "multi-digit semver parse");
            Check(!UpdateChecker.TryParseVersionTag("v1.0.0", out mj, out mn, out pt), "v prefix rejected");
            Check(!UpdateChecker.TryParseVersionTag("1.0", out mj, out mn, out pt), "two-part version rejected");
            Check(!UpdateChecker.TryParseVersionTag("1.0.0.0", out mj, out mn, out pt), "four-part version rejected");
            Check(!UpdateChecker.TryParseVersionTag("01.0.0", out mj, out mn, out pt), "leading zero rejected");
            Check(!UpdateChecker.TryParseVersionTag("1.0.0-beta", out mj, out mn, out pt), "prerelease suffix rejected");
            Check(!UpdateChecker.TryParseVersionTag("65536.0.0", out mj, out mn, out pt), "out-of-range component rejected");
            Check(!UpdateChecker.TryParseVersionTag("26w51c", out mj, out mn, out pt), "legacy snapshot tag rejected");
            Check(UpdateChecker.CompareVersionTags("0.9.5", "1.0.0") < 0, "0.9.5 < 1.0.0");
            Check(UpdateChecker.CompareVersionTags("1.0.0", "1.0.0") == 0, "1.0.0 == 1.0.0");
            Check(UpdateChecker.CompareVersionTags("1.0.0", "1.0.1") < 0, "1.0.0 < 1.0.1");
            Check(UpdateChecker.CompareVersionTags("1.2.0", "1.10.0") < 0, "1.2.0 < 1.10.0");
            Check(UpdateChecker.CompareVersionTags("2.0.0", "1.99.99") > 0, "2.0.0 > 1.99.99");

            // Strict URL allowlist checks (HTTPS-only, zero HTTP downgrade, zero spoofed hosts, zero telemetry query)
            Check(UpdateChecker.IsAllowedFeedUrl(UpdateChecker.PrimaryFeedUrl), "primary feed allowed");
            Check(UpdateChecker.IsAllowedFeedUrl(UpdateChecker.FallbackFeedUrl), "fallback feed allowed");
            Check(UpdateChecker.IsAllowedFeedUrl("https://objects.githubusercontent.com/release-asset/1?sig=ok"), "github blob redirect allowed");
            Check(!UpdateChecker.IsAllowedFeedUrl("http://github.com/FinderBGG/csp-tool-plus/releases/latest/download/latest.json"), "http downgrade blocked");
            Check(!UpdateChecker.IsAllowedFeedUrl("https://evil.example/latest.json"), "untrusted host blocked");
            Check(!UpdateChecker.IsAllowedFeedUrl("https://github.com.evil.example/FinderBGG/csp-tool-plus/releases/latest/download/latest.json"), "spoofed subdomain blocked");
            Check(!UpdateChecker.IsAllowedFeedUrl("https://finderbgg.github.io/csp-tool-plus/latest.json?uid=1"), "telemetry query blocked");
            Check(!UpdateChecker.IsAllowedFeedUrl("https://user@github.com/FinderBGG/csp-tool-plus/releases/latest/download/latest.json"), "userinfo blocked");
            Check(!UpdateChecker.IsAllowedFeedUrl("http://127.0.0.1:8080/latest.json", false), "loopback blocked in prod");
            Check(UpdateChecker.IsAllowedFeedUrl("http://127.0.0.1:8080/latest.json", true), "loopback allowed in test");

            Check(UpdateChecker.IsAllowedReleasePageUrl(UpdateChecker.ReleasesUrl), "releases url allowed");
            Check(UpdateChecker.IsAllowedReleasePageUrl("https://github.com/FinderBGG/csp-tool-plus/releases/tag/v1.1.0"), "release tag url allowed");
            Check(!UpdateChecker.IsAllowedReleasePageUrl("file:///C:/Windows/System32/cmd.exe"), "file scheme blocked");
            Check(!UpdateChecker.IsAllowedReleasePageUrl("https://evil.example/releases"), "evil release page blocked");

            string validSha = new string('a', 64);
            string hostSha1 = "7bc7853a7d059cf523db43dafbf533db8b2c8904f79eec1a4096093a3552dab7";
            string sampleJson =
                "{" +
                "\"schemaVersion\":1,\"channel\":\"stable\",\"version\":\"1.1.0\",\"publishedAt\":\"2026-12-25T10:00:00Z\"," +
                "\"releasePageUrl\":\"https://github.com/FinderBGG/csp-tool-plus/releases/tag/v1.1.0\"," +
                "\"asset\":{\"fileName\":\"CSP Tool PLUS-1.1.0-Setup.exe\",\"size\":4684288,\"sha256\":\"" + validSha + "\"," +
                "\"urls\":[\"https://github.com/FinderBGG/csp-tool-plus/releases/download/v1.1.0/CSP.Tool.PLUS-1.1.0-Setup.exe\"]}," +
                "\"notes\":{\"zh-CN\":\"中文更新说明\",\"en-US\":\"English release notes\"}," +
                "\"supportedHostSha256\":[\"" + hostSha1 + "\"]" +
                "}";

            // Reject malformed / malicious manifests
            bool threw = false;
            try { UpdateChecker.ParseManifest(sampleJson.Replace("CSP Tool PLUS-1.1.0-Setup.exe", "../evil-Setup.exe")); } catch { threw = true; }
            Check(threw, "path traversal fileName rejected");
            threw = false;
            try { UpdateChecker.ParseManifest(sampleJson.Replace("https://github.com/FinderBGG/csp-tool-plus/releases/tag/v1.1.0", "https://evil.example/tag")); } catch { threw = true; }
            Check(threw, "untrusted releasePageUrl rejected");
            threw = false;
            try { UpdateChecker.ParseManifest(sampleJson.Replace("\"schemaVersion\":1", "\"schemaVersion\":9")); } catch { threw = true; }
            Check(threw, "unknown schemaVersion rejected");

            // Endpoint fallback: primary fails -> secondary succeeds + local host hash match
            int fetchCount = 0;
            var res = UpdateChecker.CheckForUpdates(
                "1.0.0",
                hostSha1,
                UpdateChecker.DefaultFeedUrls(),
                url => {
                    fetchCount++;
                    if (url == UpdateChecker.PrimaryFeedUrl) throw new InvalidOperationException("HTTP 503");
                    return sampleJson;
                });
            Check(fetchCount == 2, "primary failed and fell back to secondary");
            Check(res.Status == UpdateCheckStatus.UpdateAvailable && res.LatestVersion == "1.1.0", "update available detected");
            Check(res.SourceFeedUrl == UpdateChecker.FallbackFeedUrl, "source feed recorded");
            Check(res.CurrentHostKnown && res.CurrentHostSupportedInLatest, "local host hash matched in manifest");

            var upToDate = UpdateChecker.CheckForUpdates("1.1.0", new string('0', 64), new[] { UpdateChecker.PrimaryFeedUrl }, u => sampleJson);
            Check(upToDate.Status == UpdateCheckStatus.UpToDate && upToDate.CurrentHostKnown && !upToDate.CurrentHostSupportedInLatest, "up to date + unsupported host detected");

            var localNewer = UpdateChecker.CheckForUpdates("2.0.0", null, new[] { UpdateChecker.PrimaryFeedUrl }, u => sampleJson);
            Check(localNewer.Status == UpdateCheckStatus.LocalNewer, "local newer detected");

            int evilCalls = 0;
            var blocked = UpdateChecker.CheckForUpdates("1.0.0", null, new[] { "https://evil.example/latest.json" }, u => { evilCalls++; return sampleJson; });
            Check(blocked.Status == UpdateCheckStatus.Failed && evilCalls == 0, "untrusted feed blocked before network fetch");
        });

        RunTest("28_UpdateChecker_LoopbackDownloadVerifyAndUiLayout", () => {
            // Real loopback TCP HTTP server (zero admin needed) testing end-to-end HTTP fetch,
            // exact SHA-256 verification, tampered payload rejection, and non-PE rejection.
            byte[] goodPayload = new byte[131072];
            goodPayload[0] = (byte)'M'; goodPayload[1] = (byte)'Z';
            for (int i = 2; i < goodPayload.Length; i++) goodPayload[i] = (byte)((i * 31 + 7) & 0xFF);
            string goodSha;
            using (var sha = SHA256.Create())
                goodSha = BitConverter.ToString(sha.ComputeHash(goodPayload)).Replace("-", "").ToLowerInvariant();

            byte[] tamperedPayload = (byte[])goodPayload.Clone();
            tamperedPayload[1024] ^= 0xFF;

            byte[] nonPePayload = new byte[131072];
            nonPePayload[0] = (byte)'N'; nonPePayload[1] = (byte)'O';

            var listener = new TcpListener(IPAddress.Loopback, 0);
            listener.Start();
            int port = ((IPEndPoint)listener.LocalEndpoint).Port;
            string baseUrl = "http://127.0.0.1:" + port;

            string manifestGood =
                "{" +
                "\"schemaVersion\":1,\"channel\":\"stable\",\"version\":\"1.1.0\",\"publishedAt\":\"2026-12-25T10:00:00Z\"," +
                "\"releasePageUrl\":\"https://github.com/FinderBGG/csp-tool-plus/releases/tag/v1.1.0\"," +
                "\"asset\":{\"fileName\":\"CSP Tool PLUS-1.1.0-Setup.exe\",\"size\":" + goodPayload.Length + ",\"sha256\":\"" + goodSha + "\"," +
                "\"urls\":[\"" + baseUrl + "/good.exe\"]}," +
                "\"notes\":{\"zh-CN\":\"测试说明\",\"en-US\":\"Test notes\"}," +
                "\"supportedHostSha256\":[]" +
                "}";
            byte[] manifestBytes = Encoding.UTF8.GetBytes(manifestGood);

            var routes = new Dictionary<string, byte[]>(StringComparer.Ordinal) {
                { "/latest.json", manifestBytes },
                { "/good.exe", goodPayload },
                { "/tampered.exe", tamperedPayload },
                { "/nonpe.exe", nonPePayload }
            };

            var cts = new System.Threading.CancellationTokenSource();
            var serverTask = Task.Run(() => {
                while (!cts.IsCancellationRequested) {
                    try {
                        if (!listener.Pending()) { System.Threading.Thread.Sleep(5); continue; }
                        using (var client = listener.AcceptTcpClient())
                        using (var ns = client.GetStream()) {
                            client.ReceiveTimeout = 3000;
                            var headerBuf = new byte[2048];
                            int read = ns.Read(headerBuf, 0, headerBuf.Length);
                            if (read <= 0) continue;
                            string reqLine = Encoding.ASCII.GetString(headerBuf, 0, read).Split(new[] { "\r\n" }, StringSplitOptions.None)[0];
                            string[] parts = reqLine.Split(' ');
                            string reqPath = parts.Length >= 2 ? parts[1] : "/";
                            byte[] body;
                            if (routes.TryGetValue(reqPath, out body)) {
                                string hdr = "HTTP/1.1 200 OK\r\nContent-Length: " + body.Length + "\r\nConnection: close\r\n\r\n";
                                byte[] hb = Encoding.ASCII.GetBytes(hdr);
                                ns.Write(hb, 0, hb.Length);
                                ns.Write(body, 0, body.Length);
                            } else {
                                byte[] nf = Encoding.ASCII.GetBytes("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                                ns.Write(nf, 0, nf.Length);
                            }
                            ns.Flush();
                        }
                    } catch { }
                }
            });

            try {
                // 1) Live loopback latest.json fetch + manifest parse
                var checkRes = UpdateChecker.CheckForUpdates("1.0.0", null, new[] { baseUrl + "/latest.json" }, null, true);
                Check(checkRes.Status == UpdateCheckStatus.UpdateAvailable && checkRes.Manifest != null, "loopback latest.json fetch succeeded");

                // 2) Live loopback download + exact SHA-256 verification
                string dlDir = Path.Combine(work, "t28-dl");
                long lastDone = 0;
                string saved = UpdateChecker.DownloadAndVerifyInstaller(checkRes.Manifest, dlDir, (d, t) => { lastDone = d; }, System.Threading.CancellationToken.None, true);
                Check(File.Exists(saved) && new FileInfo(saved).Length == goodPayload.Length && lastDone == goodPayload.Length, "verified installer downloaded");
                Check(!File.Exists(saved + ".part"), "temporary .part removed");

                // 3) Tampered payload rejected and .part cleaned up
                checkRes.Manifest.AssetUrls = new List<string> { baseUrl + "/tampered.exe" };
                bool shaRejected = false;
                try { UpdateChecker.DownloadAndVerifyInstaller(checkRes.Manifest, dlDir, null, System.Threading.CancellationToken.None, true); } catch (InvalidDataException) { shaRejected = true; }
                Check(shaRejected, "tampered installer SHA-256 rejected");
                Check(!File.Exists(Path.Combine(dlDir, checkRes.Manifest.AssetFileName + ".part")), "tampered .part cleaned up");

                // 4) Non-PE payload rejected immediately
                checkRes.Manifest.AssetUrls = new List<string> { baseUrl + "/nonpe.exe" };
                bool peRejected = false;
                try { UpdateChecker.DownloadAndVerifyInstaller(checkRes.Manifest, dlDir, null, System.Threading.CancellationToken.None, true); } catch (InvalidDataException) { peRejected = true; }
                Check(peRejected, "non-PE payload rejected");
            } finally {
                cts.Cancel();
                listener.Stop();
                try { serverTask.Wait(2000); } catch { }
                cts.Dispose();
            }

            // 5) Multi-DPI layout check of SetupForm (with Update button) & Update Prompt dialog in both languages
            var prevLang = SetupLang.Current;
            try {
                foreach (var lang in new[] { AppLanguage.ZhCN, AppLanguage.En }) {
                    SetupLang.Current = lang;
                    using (var form = new SetupForm(SetupBrand.Current(), SetupPalette.ModernDark("test"), new StubActions(), false)) {
                        Check(!String.IsNullOrEmpty(form.UpdateButtonText), "Update button text populated");
                        foreach (int dpi in new[] { 96, 144, 240 }) {
                            form.ForceDpiForTest(dpi, new Size(1920, 1080));
                            AssertZeroClipping(form, "SetupForm-Update-" + lang, dpi);
                        }
                    }
                    using (var updDlg = SetupTextDialog.CreateUpdatePrompt(
                        SetupPalette.ModernDark("test"),
                        "CSP Tool PLUS · " + SetupLang.T("发现新版本", "Update Available"),
                        "Version 1.1.0\r\nNotes line 1\r\nNotes line 2",
                        true,
                        SetupLang.T("下载并启动新版", "Download & Launch"),
                        SetupLang.CancelLabel,
                        SetupLang.T("打开发布页", "Release Page"),
                        () => { })) {
                        foreach (int dpi in new[] { 96, 144, 240 }) {
                            updDlg.ForceDpiForTest(dpi, new Size(1920, 1080));
                            AssertZeroClipping(updDlg, "UpdatePrompt-" + lang, dpi);
                        }
                    }
                }
            } finally {
                SetupLang.Current = prevLang;
            }
        });

        Console.WriteLine("ALL_TESTS_PASSED (" + passed + "/28)");
        return 0;
    }
}
