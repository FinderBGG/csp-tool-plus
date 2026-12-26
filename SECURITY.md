# Security Policy / 安全策略

## Reporting a Vulnerability / 报告安全漏洞

If you discover a security issue in **CSP Tool PLUS** (for example: installer privilege/path-handling defects, DLL search-order issues, parser memory safety bugs, or unexpected data disclosure in diagnostic exports), **please do not disclose it in a public issue before maintainers can review it.**

如您发现 **CSP Tool PLUS** 存在安全问题（例如安装器提权或路径处理缺陷、DLL 加载路径风险、解析器内存安全隐患、诊断导出意外泄露敏感信息等），**请在维护者复核前避免直接公开披露细节。**

### Preferred Private Reporting Channels / 推荐的私密反馈方式

1. **GitHub Private Vulnerability Reporting**: Use the repository's **Security -> Advisories -> Report a vulnerability** entry on `https://github.com/FinderBGG/csp-tool-plus/security/advisories/new` (when enabled).
2. **Minimal Public Ping**: If private advisories are unavailable, open a brief issue stating only that you need a private channel for a security report, without attaching exploit inputs, raw host binaries, or personal logs.

### What to Include / 建议附带的最少信息

- CSP Tool PLUS release version (from `VERSION` or installer About dialog) and build SHA-256 (`SHA256SUMS.txt`).
- Windows version & architecture (e.g., Windows 10/11 x64).
- Minimal reproduction steps and observed vs. expected behavior.
- **Redacted** diagnostic evidence only — by default, `Setup.exe --report` masks common Windows user-profile names (`\` and `/`), UNC share hosts/names (`\\<UNC_HOST>\<UNC_SHARE>`), and common artwork filenames (`<PROJECT>.clip`, `.psd`, etc.). Always inspect any excerpt for custom folder names or sensitive identifiers before sharing externally; do **not** run `--full-unredacted` for external sharing, and never upload artwork (`.clip` / `.sut`), host executables, or unrelated logs.

## Security Design Boundaries / 安全设计边界

- **Host Modification Scope**: CSP Tool PLUS modifies supported host processes at runtime using SHA-256-verified Profile v2 definitions, runtime byte guards, and CrashGuard SafeMode isolation. It is an unofficial plug-in suite and requires users to back up active work before installing or upgrading.
- **Installer Privilege Separation**:
  - When a target host directory is write-protected, Setup prompts explicitly before requesting UAC elevation.
  - When offering to launch the host after an elevated install, Setup attempts medium-integrity (standard user) launch via the desktop shell token (`HostLauncher.TryLaunchNormalPrivilege`) and refuses to silently spawn an elevated host process if normal-privilege launch is unavailable.
- **Unsupported Host Protection**: Setup blocks installation to unrecognized executables by default unless the user explicitly opts into experimental trial mode (`--allow-unsupported-trial` in CLI or explicit confirmation in GUI).
- **Zero Telemetry / Manual On-Demand Update Checks Only**: CSP Tool PLUS sends zero telemetry, makes no background or startup network requests, and performs no silent auto-updates. Network access occurs strictly when the user explicitly clicks **Check for Updates** in the host menu or **Update** / `--check-update` in Setup, fetching static HTTPS `latest.json` from official allowlisted GitHub endpoints (`github.com/FinderBGG/csp-tool-plus` with fallback to `finderbgg.github.io/csp-tool-plus`). Host compatibility is checked locally against the downloaded SHA-256 list without uploading your host hash; in-host checks only open the official release page in your browser, and Setup enforces strict file-size, PE-header, and SHA-256 verification before launching a downloaded installer. All configuration, backups, and diagnostic bundles stay local to the user's machine.
