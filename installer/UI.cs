using System;
using System.IO;
using System.Drawing;
using System.Diagnostics;
using System.Windows.Forms;
using System.Threading.Tasks;

public static class Runner {
    public static string LastReport;
    public static string LastReportWarning;

    static void RememberReport(Report report) {
        if (report != null && !String.IsNullOrEmpty(report.DirectoryPath) && Directory.Exists(report.DirectoryPath))
            LastReport = report.DirectoryPath;
    }

    internal static bool CompleteReport(Report report, bool success, ref string message) {
        if (report == null) return false;
        try {
            report.Finish(success, message);
            RememberReport(report);
            if (!String.IsNullOrEmpty(report.ArchivePath) && File.Exists(report.ArchivePath))
                message += "\r\n报告：" + report.ArchivePath;
            else if (!String.IsNullOrEmpty(report.DirectoryPath) && Directory.Exists(report.DirectoryPath))
                message += "\r\n记录：" + report.DirectoryPath;
            return true;
        } catch (Exception e) {
            LastReportWarning = "报告保存或导出失败：" + e.Message;
            message += "\r\n" + LastReportWarning;
            RememberReport(report);
            if (!String.IsNullOrEmpty(report.DirectoryPath) && Directory.Exists(report.DirectoryPath))
                message += "\r\n已有记录：" + report.DirectoryPath;
            report.Event("report_finalization_failed", e.Message);
            return false;
        }
    }

    public static DiscoveryResult FindTargets(string output) {
        LastReportWarning = null;
        var report = new Report("discover", "", output);
        RememberReport(report);
        DiscoveryResult result;
        try {
            result = Discovery.Find();
            report.Fields["discovery"] = result;
        } catch (Exception e) {
            report.Fields["exception"] = e.ToString();
            string failure = e.Message;
            CompleteReport(report, false, ref failure);
            throw;
        }
        string message = "找到 " + result.Targets.Count + " 个主程序路径；自动查找不代表兼容性验证。";
        CompleteReport(report, true, ref message);
        return result;
    }

    public static int Run(string action, string exe, string output, out string message) {
        LastReportWarning = null;
        Report report = null;
        int code = 0;
        try {
            report = new Report(action, exe, output);
            RememberReport(report);
            Engine.LoadPayload();
            exe = Engine.NormalizeExecutable(exe);
            report.Fields["target"] = exe;
            if (action == "uninstall") {
                try { Diagnostics.Inspect(exe, report); } catch (Exception e) { report.Event("host_diagnostics_unavailable", e.Message); }
            } else {
                Diagnostics.Inspect(exe, report);
            }
            if (action == "install") {
                message = Engine.Install(exe, report);
            } else if (action == "uninstall") {
                message = Engine.Uninstall(exe, report);
            } else if (action == "report") {
                Diagnostics.RuntimeLogs(exe, report);
                DiagnosticEvidence.Collect(exe, report);
                message = DiagnosticEvidence.Summary(report);
            } else if (action == "check") {
                Engine.Supported(exe);
                string root = Engine.Root(exe);
                Engine.Dependencies(root);
                string hash = Engine.HashFile(exe);
                message = Engine.KnownHost(hash)
                    ? "检查结果：支持当前主程序。"
                    : "检查结果：不支持当前主程序。";
                string compState = report.Fields["componentState"] as string;
                if (compState == "matches_release") message += "\r\n当前目录组件状态：已部署且完全匹配此发行版。";
                else if (compState == "incomplete_or_different") message += "\r\n当前目录组件状态：检测到旧版或部分组件文件。";
                if (!Engine.IsAdministrator() && !Engine.CanWriteDirectory(root))
                    message += "\r\n权限提示：目标目录受系统保护，安装或卸载时将请求管理员权限。";
            } else {
                throw new Exception("Unknown action. Use --discover, --check, --install, --uninstall or --report.");
            }
        } catch (Exception e) {
            code = 1;
            message = e.Message;
            for (Exception reason = e; reason != null; reason = reason.InnerException)
                if (reason is UnauthorizedAccessException) {
                    message += "\r\n目标目录需要更高权限；请右键以“以管理员身份运行”此安装器后重试。";
                    break;
                }
            if (report != null) {
                report.Fields["exception"] = e.ToString();
                try {
                    if (action == "report") {
                        Diagnostics.RuntimeLogs(exe, report);
                        DiagnosticEvidence.Collect(exe, report);
                    }
                } catch (Exception logError) {
                    report.Event("runtime_collection_failed", logError.Message);
                }
            }
        }
        bool reported = CompleteReport(report, code == 0, ref message);
        if (!reported && code == 0 && action == "report") code = 2;
        return code;
    }
}

public static class Program {
    [STAThread]
    public static int Main(string[] args) {
        DpiSupport.EnablePerMonitorV2();
        if (args.Length == 4 && args[0] == "--monitor") return TrialMonitor.Run(args[1], args[2], args[3]);
        if (args.Length > 0 && args[0] == "--monitor") return 2;
        if (args.Length >= 2 && args[0] == "--gui-target") {
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            Application.Run(new SetupForm(args[1]));
            return 0;
        }
        if (args.Length > 0) {
            string message;
            string output = null;
            for (int i = 1; i + 1 < args.Length; i++)
                if (args[i] == "--output") output = args[++i];
            if (args[0] == "--discover") try {
                Console.WriteLine(Engine.Json.Serialize(Runner.FindTargets(output)));
                return 0;
            } catch (Exception e) {
                Console.WriteLine(e.Message);
                return 1;
            }
            int result = Runner.Run(args[0].TrimStart('-'), args.Length > 1 ? args[1] : "", output, out message);
            Console.WriteLine(message);
            return result;
        }
        Application.EnableVisualStyles();
        Application.SetCompatibleTextRenderingDefault(false);
        Application.Run(new SetupForm());
        return 0;
    }
}
