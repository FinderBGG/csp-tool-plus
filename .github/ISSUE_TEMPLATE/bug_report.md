---
name: Bug Report / 问题反馈
about: Report a compatibility, installer, rendering, or stability issue (minimal redacted evidence only)
title: "[Bug]: "
labels: ["bug"]
assignees: []
---

> **Privacy Reminder / 隐私提醒**
> - Do **not** upload raw artwork files (`.clip`, `.sut`), host executables, or full unredacted system logs.
> - `Setup.exe --report` redacts common Windows user-profile names (`\` and `/`), UNC share hosts/shares (`\\<UNC_HOST>\<UNC_SHARE>`), and common artwork filenames (`<PROJECT>.clip`, etc.) by default. **Default redaction does not guarantee all custom folder names are hidden — always review every excerpt before posting**, and never use `--full-unredacted` for public issues.
> - For security vulnerabilities, see [`SECURITY.md`](../../SECURITY.md) instead of opening a public issue.

## 1. Environment / 运行环境

- **CSP Tool PLUS version** (`VERSION` / installer About dialog):
- **Installer SHA-256** (if applicable):
- **Windows version & DPI scaling** (e.g., Windows 11 23H2 x64, 150% @ 1920x1080):
- **GPU & driver version** (or Software/WARP if no dedicated D3D11 GPU):
- **VC++ x64 Redistributable installed?**: Yes / No / Unsure

## 2. Host Check Result / 主程序检查结果

Run `Setup.exe --check --json "<path-to-host-exe>"` (or click **Check Compatibility** in Setup) and paste the redacted result (omit personal usernames/paths):

- **Support status**: `Supported` / `Unsupported` / `InvalidHost`
- **Host executable SHA-256** (copy `hostSha256` from `--check --json`, or `exeSha256` from local `report.json` — do **not** attach the EXE):
- **Package version** (`packageVersion` from `--check --json` / `report.json`):
- **Profile revision** (if reported):

## 3. Component & Reproduction Steps / 涉及模块与复现步骤

- **Affected area**: Installer / Loader / Core / Brush Optimization / Smooth Filters / OKLab Dialog / V-HSV / ColorMix (Enhanced Blending) / Other
- **Steps to reproduce**:
  1.
  2.
  3.
- **Expected behavior**:
- **Actual behavior**:

## 4. Minimal Evidence / 最小脱敏证据

Paste only the relevant redacted lines from the default diagnostic bundle (`report.json` summary, `events.jsonl`, or relevant log tail — never upload full personal directories or raw projects):

```text
(paste redacted log excerpt here)
```
