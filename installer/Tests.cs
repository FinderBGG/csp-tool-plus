using System;
using System.IO;
using System.Linq;
using System.Collections.Generic;
using System.Drawing;
using System.Text;
using System.Windows.Forms;

public static class Tests {
    sealed class StubActions : ISetupActions {
        public DiscoveryResult FindTargets() { return new DiscoveryResult(); }
        public SetupActionResult Run(string mode, string path) { return new SetupActionResult { Code = 0, Message = "ok" }; }
        public void Remember(string path) { }
        public string LastReport { get { return null; } }
    }

    static void AssertZeroClipping(Control container, string tag, int dpi) {
        var visible = new List<Control>();
        foreach (Control c in container.Controls) {
            if (!c.Visible) continue;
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
                    if (!child.Visible) continue;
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
            body();
            passed++;
            Console.WriteLine("[PASS] " + name);
        } catch (Exception e) {
            Console.Error.WriteLine("[FAIL] " + name + ": " + e);
            throw;
        } finally {
            Engine.BeforeSwap = null;
            Engine.TransactionCheckpoint = null;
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
            Check(Engine.Manifest.Profiles.Count == 5, "5 embedded host profiles");
            Check(Engine.Names.Length == 41, "41 managed payload files (35 DLL + index + 5 profiles)");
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
                "818f40a8ac56e0cb21ce4c1a58baa9c217f6ee4494ae15813ca61be23b5185ab"  // UDM 4.0.5
            };
            foreach (string s in expectedShas) {
                Check(Engine.KnownHost(s), "KnownHost: " + s);
                var prof = Engine.Profile(s);
                Check(prof != null && !prof.Experimental && prof.ModulesVerified == prof.ModulesTotal, "Verified profile: " + s);
            }
            Check(Engine.Profile("fa35039c92af8472fd77de789a0f978c41a0946f9e707e945fdf37b3d69544ee").IsPacked, "CSP 5.1.0 isPacked=true");
            Check(Engine.Profile("818f40a8ac56e0cb21ce4c1a58baa9c217f6ee4494ae15813ca61be23b5185ab").Family == "udm_pro", "UDM family=udm_pro");
        });

        RunTest("2_FreshInstall_Csp52Defaults_AutoUninstallReinstall_UninstallPreservesSettings", () => {
            string dir = MakeHostDir(work, "t2-fresh", "UDMPaintPRO.exe", 0x11);
            var r1 = new Report("install", Path.Combine(dir, "UDMPaintPRO.exe"), Path.Combine(work, "r2"));
            string msg1 = Engine.InstallFiles(dir, r1, () => { }, "UDMPaintPRO.exe");
            Check(msg1.Contains("41 个核心组件与配置已写入"), "Install message mentions 41 files");
            Check(msg1.Contains("不支持当前主程序"), "Unknown synthetic PE reported as unsupported");
            foreach (string forbidden in new[] { "5.2.1", "5.2.0", "5.1.5", "5.1.0", "4.0.5", "CLIP STUDIO PAINT", "UDM 4" })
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

            // Reinstall automatically uninstalls previous plugin first, preserves user settings, and installs cleanly
            var r2 = new Report("install", Path.Combine(dir, "UDMPaintPRO.exe"), Path.Combine(work, "r2"));
            string msg2 = Engine.InstallFiles(dir, r2, () => { }, "UDMPaintPRO.exe");
            Check(msg2.Contains("已自动卸载之前的插件"), "Reinstall auto-uninstalled prior plugin: " + msg2);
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
            Engine.InstallFiles(dir, r1, () => { }, "CLIPStudioPaint.exe");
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
            try { Engine.InstallFiles(dir, r1, () => { }, "CLIPStudioPaint.exe"); }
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
            Engine.InstallFiles(dirA, rA1, () => { }, "CLIPStudioPaint.exe");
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

            // Installing over legacy v1/upstream receipt should automatically uninstall it and install clean release
            var rIns = new Report("install", exe, Path.Combine(work, "r6"));
            string imsg = Engine.InstallFiles(dir, rIns, () => { }, "CLIPStudioPaint.exe");
            Check(imsg.Contains("已自动卸载之前的插件"), "Legacy v1 auto-uninstalled before clean install: " + imsg);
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
            Engine.InstallFiles(dir, r1, () => { }, "CLIPStudioPaint.exe");

            byte[] upgradedExe = MakeMinimalX64Pe(0x67);
            File.WriteAllBytes(exe, upgradedExe);
            string upgradedHash = Engine.Hash(upgradedExe);
            var r2 = new Report("install", exe, Path.Combine(work, "r7"));
            string msgA = Engine.InstallFiles(dir, r2, () => { }, "CLIPStudioPaint.exe");
            Check(msgA.Contains("已自动卸载之前的插件"), "Upgraded host auto-uninstalled prior plugin: " + msgA);
            Check(Engine.HashFile(exe) == upgradedHash, "Upgraded host EXE left untouched");
            Check(Engine.ReadReceipt(dir).HostHash == upgradedHash, "New receipt records upgraded host hash");

            // Case B: Prior plugin file manually tampered + stray CSPAddrTable.json -> auto backup & clean prior plugin, then install new release
            File.WriteAllBytes(Path.Combine(dir, "CSPPlusCore.dll"), Encoding.UTF8.GetBytes("MANUALLY-SWAPPED-DLL"));
            File.WriteAllBytes(Path.Combine(dir, "CSPAddrTable.json"), Encoding.UTF8.GetBytes("{\"legacy\":true}"));
            var r3 = new Report("install", exe, Path.Combine(work, "r7"));
            string msgB = Engine.InstallFiles(dir, r3, () => { }, "CLIPStudioPaint.exe");
            Check(msgB.Contains("已先备份并自动清理旧插件"), "Tampered prior plugin backed up & cleaned before reinstall: " + msgB);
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
            Engine.InstallFiles(dir, r1, () => { }, "CLIPStudioPaint.exe");
            var receipt = Engine.ReadReceipt(dir);
            string id = Engine.InstallationIdentity(receipt);
            Check(receipt.TrialPending, "TrialPending starts true");

            var rm = new Report("trial-monitor", exe, Path.Combine(work, "r9"));
            DateTime installed = DateTime.Parse(receipt.InstalledUtc, null, System.Globalization.DateTimeStyles.RoundtripKind).ToUniversalTime();
            var status = new StartupStatus {
                build = TrialMonitor.Build, exe = exe, pid = 4242, phase = "ready", reason = "initialization_complete",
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
            Engine.InstallFiles(dirF, new Report("install", exeF, Path.Combine(work, "r9")), () => { }, "UDMPaintPRO.exe");
            var recF = Engine.ReadReceipt(dirF);
            string idF = Engine.InstallationIdentity(recF);
            DateTime insF = DateTime.Parse(recF.InstalledUtc, null, System.Globalization.DateTimeStyles.RoundtripKind).ToUniversalTime();
            var failStatus = new StartupStatus {
                build = TrialMonitor.Build, exe = exeF, pid = 5151, phase = "failed", reason = "guard_mismatch",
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
            string notices = SetupBrand.Notices();
            Check(notices.Contains("MinHook") && notices.Contains("Tsuda Kageyu") && notices.Contains("ok_color") && notices.Length > 1000, "Embedded third-party notices decoded");
            Check(!notices.Contains("MM" + "mmmoko") && !notices.Contains("Sk" + "ia") && !notices.Contains("dui" + "lib") && !notices.Contains("SD" + "L3"),
                "Notices contain zero removed upstream dependencies");
            var palette = SetupPalette.Load("UNIFIED");
            Check(palette != null && palette.Window.A == 255, "Palette loaded");
        });

        RunTest("11_ReadOnlySupportCheck_HidesSpecificVersionNames", () => {
            string[] forbiddenTokens = { "5.2.1", "5.2.0", "5.1.5", "5.1.0", "4.0.5", "CLIP STUDIO PAINT", "UDM 4" };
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

            using (var about = new SetupTextDialog(palette, "CSP Tool PLUS · 关于",
                "CSP Tool PLUS\r\n清漆层 26w51b（统一安装器 · 内置笔刷优化）\r\n\r\n" + SetupBrand.Notices(), false)) {
                Check(!about.ShowInTaskbar, "AboutDialog must not show in taskbar");
                about.CreateControl();
                foreach (var sc in scenarios) {
                    about.ForceDpiForTest(sc.Item2, sc.Item3);
                    Check(about.Width <= sc.Item3.Width && about.Height <= sc.Item3.Height,
                        "AboutDialog exceeds working area in " + sc.Item1 + ": dlg=" + about.Size + " wa=" + sc.Item3);
                    AssertZeroClipping(about, "AboutDialog[" + sc.Item1 + "]", sc.Item2);
                }
            }
        });

        Console.WriteLine("ALL_TESTS_PASSED (" + passed + "/12)");
        return 0;
    }
}
