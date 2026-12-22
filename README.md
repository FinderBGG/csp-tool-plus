# CSP Tool PLUS

**English** | [简体中文](README.zh-CN.md)

[Compatibility & Safety](#compatibility-safety--recovery) · [Requirements](#system-requirements) · [Architecture](#architecture) · [Verification Scope](#verification-scope--known-limitations) · [Build from Source](#building-from-source-windows-x64) · [Support & Security](#reporting-issues--security) · [License](#license--third-party-notices)

**CSP Tool PLUS** is an independent, unofficial Windows x64 enhancement plug-in suite and transactional installer for compatible illustration host applications. It modifies supported host processes at runtime using SHA-256-verified compatibility profiles and runtime byte guards.

> **Disclaimer**: CSP Tool PLUS is an unofficial project and is not affiliated with, endorsed by, or sponsored by any host software vendor. This repository contains no host executables and no external UI frameworks.

---

## Compatibility, Safety & Recovery

### 1. Before You Install (Safe Workflow)

1. **Save all open artwork and close the target host application completely.**
2. **Run a read-only compatibility check first**:
   - GUI: launch `CSP Tool PLUS-<version>-Setup.exe`, select your host `.exe`, and click **Check Compatibility**.
   - CLI: `Setup.exe --check --json "<path-to-host.exe>"`
3. **Test on a copy of a project** (including save, close, and reopen) before relying on any new build in production.

### 2. Tested Supported Host Versions & Compatibility Matching

The following **standard (unpacked) Windows x64** host builds have been verified with bundled Profile v2 definitions:

| Host Software | Tested Version (Unpacked) | Architecture |
| --- | --- | --- |
| **CLIP STUDIO PAINT** | `5.2.1` | Windows x64 |
| **CLIP STUDIO PAINT** | `5.2.0` | Windows x64 |
| **CLIP STUDIO PAINT** | `5.1.5` | Windows x64 |
| **UDM PAINT PRO** (优动漫 PAINT PRO) | `4.0.5` | Windows x64 |

> **Note**: Packed/obfuscated builds are not listed above. Final compatibility is always determined strictly by exact executable SHA-256 matching in the installer.

- **Exact Executable SHA-256 Matching**: Compatibility is determined strictly by the host executable's SHA-256 digest matched against bundled Profile v2 definitions (`profiles/index.json`). Even for the versions listed above, regional, packed, or modified builds can have distinct hashes, so always run **Check Compatibility** (the installer UI shows whether your specific executable is supported or unsupported).
- **Default Unsupported-Host Protection**: If the selected executable's SHA-256 does not match a bundled profile, **Setup blocks installation by default without modifying any files** (GUI shows `Unsupported` and requires explicit confirmation for experimental trial; CLI returns exit code `1` with `outcome: "BlockedUnsupported"` unless `--allow-unsupported-trial` is explicitly passed).
- **Per-Module Runtime Guards**: Even on a supported host, individual modules verify expected code/data byte guards at startup and safely decline or degrade via CrashGuard SafeMode if an invariant does not match.

### 3. Startup Verification, Trial Window & Recovery Paths

- **Launch & Stabilization Window**: After installing, launch the target host within **15 minutes** and keep it running for at least **10 seconds** to complete startup verification.
  - If the host reports a version- and generation-matched `ready` (or `degraded` when optional modules fall back cleanly) receipt and stays open for **10 seconds**, verification completes (`verified` / `verified_degraded`).
  - If the host reports `ready` and exits normally before 10 seconds elapse (including a complete launch-and-exit between monitor polls), Setup records `exited_early_retry` and does **not** treat a quick manual close as a crash.
  - If the host fails initialization (`failed`) or exits without ever producing a `ready`/`degraded` receipt (and no transient receipt I/O lock error occurred), TrialMonitor automatically rolls back to the previous working state after the host exits.
  - If the **2-hour** monitor window elapses without completing verification—or if the background monitor process was terminated by a reboot or power loss—Setup detects the expired/missing monitor on the next check (`expired_unverified` or `pendingActionRequired: true`) and provides three explicit recovery actions (in GUI prompts and CLI):
    - **Resume Monitor**: `Setup.exe --resume-monitor "<path-to-host.exe>"` (restarts a fresh 2-hour verification monitor without touching backups)
    - **Confirm & Keep**: `Setup.exe --confirm-keep "<path-to-host.exe>"` (clears the pending prompt while preserving uninstall backups)
    - **Restore / Rollback**: `Setup.exe --restore-trial "<path-to-host.exe>"` (restores the previous version on upgrade, or uninstalls cleanly on a fresh install)

### 4. Data Impact, Backups & Distinction Between Maintenance Flows

- **Single-Transaction Atomic Upgrades**: Installing over an existing version runs in a single journaled transaction (`CSPPlus-pending.json`), retiring outdated files from earlier releases while validating the new receipt with the same parser before commit. If a swap or pre-commit step fails, Setup rolls back to the prior working DLLs and receipt (`CSPPlus-install.json`). If a post-commit cleanup step fails after the new receipt is already committed, Setup explicitly reports `committed_post_error` instead of claiming a rollback.
- **Original Baseline Preservation**: Pre-install files are preserved in `<HostDir>\CSPPlus-backups\` using short slot names (`b-<id>/fNNN.bak`) to avoid Windows `MAX_PATH` exhaustion. Upgrading over locally modified files preserves the original pre-install baseline for uninstall while archiving local edits separately. If a required baseline backup is corrupted or missing, upgrade aborts without deleting files.
- **User Settings Preserved**: Personal configuration (`CSPMOD-Idle.ini`), backups, and diagnostic logs are preserved across upgrades and uninstalls.
- **Global Bilingual UI (`System (Auto)` / `简体中文` / `English`)**:
  - Both the Setup installer and the in-host plug-in UI support Simplified Chinese and English out of the box, following the OS/host language automatically.
  - Inside the host, open **CSP Tool PLUS → Tool Settings → Global Switches** to switch **Language** (`界面语言`) live between `System (Auto)`, `简体中文`, and `English` (saved to `[UI] Language` in `CSPMOD-Idle.ini`, applying across Tool Settings, About, Check for Updates, HUD, and menus).
- **Maintenance & Update Flows**:
  - **Compatibility Check (read-only)**: `Setup.exe --check --json "<path-to-host.exe>"` — checks host SHA-256 (`hostSha256`), write permission, VC++ runtime, and any pending/lost monitor state without modifying files.
  - **Interrupted Transaction Recovery (`CSPPlus-pending.json`)**: If a crash or power loss interrupted an in-progress install/uninstall, close the host and re-run Install or Uninstall to reconcile `CSPPlus-pending.json` automatically.
  - **Normal Uninstall**: Close the host and run GUI **Uninstall** or `Setup.exe --uninstall "<path-to-host.exe>"` to restore pre-install baseline files and remove managed plug-in entries.
  - **Expired / Lost Trial Monitor**: Use `--resume-monitor`, `--confirm-keep`, or `--restore-trial` (or the GUI recovery prompt shown after Check Compatibility).
  - **Manual Update Check (Zero Telemetry)**:
    - **Installer**: Click **Update** in Setup GUI or run `Setup.exe --check-update [--json] [<optional-host.exe>]` to query the static HTTPS release feed (`latest.json`), check local host-hash support without uploading your host hash, and optionally download & SHA-256-verify the official installer.
    - **In-Host Menu (`CSP Tool PLUS → Check for Updates...`)**: Opens a launcher-style rounded update dialog strictly on manual click (never on startup or timer), dynamically loads System32 `winhttp.dll` over TLS 1.2/1.3 with an official-host allowlist, and opens only verified GitHub Releases URLs in your browser (never downloads or executes binaries inside the host painting process).
- **Privilege Separation**: When installing into a protected directory (such as `Program Files`), Setup prompts before requesting UAC elevation. After an elevated install, Setup attempts to launch the host with standard (medium-integrity) user privileges and refuses to silently spawn an elevated host if de-elevation is unavailable.

---

## System Requirements

### End-User Runtime Requirements

| Requirement | Details | What Happens If Missing |
| --- | --- | --- |
| **Operating System** | Windows 10 / 11 x64 | Unsupported on 32-bit Windows or non-Windows OS |
| **Visual C++ Runtime (x64)** | Microsoft Visual C++ 2015–2022 Redistributable (x64) — required for `vcruntime140.dll`, `vcruntime140_1.dll`, and `msvcp140.dll` (imported by compiled native DLLs; compiled with `_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR=1` for older `msvcp140.dll` ABI compatibility) | Setup checks required runtime DLLs and reports missing dependencies; install the official Microsoft x64 VC++ Redistributable before launching the host |
| **.NET Framework** | .NET Framework 4.x (built into Windows 10 / 11) | Required to run `Setup.exe` |
| **Direct3D 11 GPU (Optional per subsystem)** | Hardware D3D11-capable GPU recommended for compute-shader acceleration | See per-module GPU / CPU fallback table below |

#### GPU vs. Software / CPU Fallback by Subsystem

| Subsystem | Hardware D3D11 GPU | Software (WARP) / No Dedicated GPU |
| --- | --- | --- |
| **Loader & Core Hooks (`AA_CSPPlusLoader.dll`, `CSPPlusCore.dll`)** | Not required (CPU / Win32) | Full support |
| **Native UI (`WorkTimeSettings`, `CspPlusMenu`, `UpdateChecker`, OKLab Dialogs)** | Direct2D hardware/software render targets | Falls back to Direct2D software/WARP or GDI rendering |
| **Brush Engine (`CSP_BrushLab.dll`)** | D3D11 compute VRAM tile pool + wet-mix compositor | Falls back to owned-CPU / host native CPU path on missing D3D11 or device fault |
| **31 Smooth Filters (`SmoothFilter_*.dll`, `SmoothFilter_NativePasses.dll`)** | D3D11 HLSL compute shaders | Software/WARP D3D11 device or CPU fallback depending on filter pass; significantly slower than hardware GPU |
| **Free Transform GPU Preview** | D3D11 preview path | Falls back to host native path if D3D11 device initialization fails |

### Contributor Build Prerequisites

Contributors building from source additionally need:

- **Visual Studio 2022+** (or Visual Studio Build Tools) with **Desktop development with C++** (`cl.exe`, `ml64.exe`, `link.exe`, `rc.exe`)
- **Windows 10 / 11 SDK** (`fxc.exe` for HLSL compute shaders)
- **.NET Framework 4.x** (`csc.exe`, built into Windows)
- **Python 3.10+** with hash-pinned build dependencies (`requirements-release.txt`; `requirements.txt` contains loose dev ranges without hashes):

```powershell
python -m pip install --require-hashes -r requirements-release.txt
```

If Python dependencies are missing on a clean machine, `build_all.py` fails immediately at preflight and records `overall_passed: false` in `out/build_all_report.json`. Hardware GPU tests require a local Direct3D 11 hardware adapter (headless CI or software-graphics machines should pass `--skip-gpu-tests`, which records GPU suites explicitly as `SKIPPED`).

---

## Architecture

- **`AA_CSPPlusLoader.dll`** (`loader/`, pure C11): Minimal alphabetical plug-in bootstrapper (`moduleKind = 0`, zero extra filter menu entries) that validates canonical `<HostDir>\CSPPlusCore.dll` before loading, executes the two-phase `CSPPlus_Initialize` -> `CSPPlus_CommitInitializationV2` / `CSPPlus_GetInitStatusV1` / `CSPPlus_AbortInitialization` handshake, and writes flushed atomic startup receipts (`ready` / `degraded` / `failed`) with process creation timestamps.
- **`CSPPlusCore.dll`** (`core/`, `ui/`, `modules/`): Unified native core implementing Profile v2 verification, runtime byte guards, `VirtualProtectEx` fallback for packed hosts, transactional hook/patch engine with CrashGuard SafeMode, global bilingual UI language engine (`UiLanguage`), launcher-style manual Update Checker, native Win32 + Direct2D UI dialogs, V-HSV precision color model, `ColorMix` enhanced blending modes, smooth tonal live-preview hooks, Free Transform preview, Canvas Flip, History Optimize, Scrollbar Hide, Brush Size HUD, Navigator Preview, Search Box Popup, Layer Label styling, TimeLapse export, and batch Apply Effects.
- **`CSP_BrushLab.dll`** (`brushlab/`): Isolated D3D11 compute + owned-CPU brush pipeline, VRAM tile pool, wet-mix GPU compositor, cursor outline, and stylus/mouse bridge (zero static import of `CSPPlusCore.dll`).
- **31 Smooth Filters + `SmoothFilter_NativePasses.dll`** (`filters/`): HLSL compute-shader filters compiled against `include/TriglavAbi.h`.
- **Unified Installer** (`installer/`): Single-file `.NET Framework 4.x` WinForms/CLI installer with bilingual (Chinese/English) UI, Per-Monitor V2 DPI layout, single-transaction upgrades, privacy-redacted diagnostics (`--report`), machine-readable `--json` CLI output, and `TrialMonitor` startup auto-recovery.

### Repository Layout

```text
include/          Shared C/C++ contracts (CspPlusCoreApi.h, CspPlusExports.h, CspPlusVersion.h, TriglavAbi.h, HostProfileV2.h)
loader/           AA_CSPPlusLoader.dll (pure C11) & loader handshake/path tests
core/             Core services, UiLanguage, UpdateChecker, Profile v2 loader, VHSV & companion modules
ui/               Native Win32/D2D settings, menus & dialogs
modules/          Modular subsystems (brush_bridge, transform, color_preview, timelapse, effects_batch, custom_adj, tonal_hooks, color_mix)
filters/          31 SmoothFilter_* plugins + SmoothFilter_NativePasses (HLSL + D3D11)
brushlab/         CSP_BrushLab.dll GPU/CPU brush engine & test_inventory.json
installer/        Unified multi-DPI Setup.exe (C# WinForms + CLI)
profiles/         LF-canonicalized Profile v2 host definitions & index.json
third_party/      Vendored MinHook + HDE 32/64 (BSD-2-Clause; see LOCAL_MODIFICATIONS.md)
build/            Toolchain discovery, profile preflight, unified core assembly & 5-gate pre-package audit
tests/            ABI layout, loader smoke, core/UI/VHSV/UpdateChecker & filter regression tests
VERSION           Single source of truth for release version tag
build_all.py      Single-command end-to-end build, audit & packaging entry point
```

---

## Verification Scope & Known Limitations

Quality claims in this repository separate **Regular Automated CI / Offline Suites**, **Local Hardware GPU & Standalone Benchmarks**, and **Manual Real-Host Verification**, using consistent accounting for memory budgets (including undo/staging buffers), end-to-end host EXE reads, and visual output:

| Tier | Entry Command & Report | Scope & Exact Covered Parameters |
| --- | --- | --- |
| **1. Regular Automated Offline / CI Suites** | `python -O build_all.py --skip-gpu-tests` (`out/build_all_report.json`, `out/zero_upstream_audit_report.json`, `out/installer-work/tests.log`) | • **Profiles** (`build/check_profiles.py`): canonical LF & SHA-256 across `autocrlf=true/false` and `git archive`.<br>• **Loader (`loader/build_loader.py`)**: smoke + `13/13` handshake/path/5-flag/contradictory-status/tmp-cleanup tests.<br>• **Core, UI, OKLab & Module Suites (`/UNDEBUG`)**: manifest-pinned `22` core/UI/VHSV/CrashGuard/Profile/UpdateChecker tests (covering bilingual ZH/EN UI & `96–240 DPI` zero-clipping checks), ABI layout, OKLab layouts across `96–240 DPI` (including `300/320px` narrow bounds), strict decimal JSON + locale/surrogate checks across all 3 parsers, and BrushLab CPU suites.<br>• **Installer Suite (`28/28`)**: atomic upgrade & retired-filter rollback, post-commit error distinction, poll-gap early exit & `1/6/9.9/10/12s` boundaries, lost/expired monitor recovery (`--resume-monitor` / `--confirm-keep` / `--restore-trial`), same-dir EXE isolation & UTF-8 `--check --json` (`hostSha256`), sharing-violation retry, multi-PID order independence, `latest.json` O(1) probe (`500` noise files) & PID-targeted probe (`200` noise files), `32 MiB` end-to-end host hashing (`<= 2` reads across `Inspect` + `InstallFiles` + `Apply`; backup verification bytes tracked separately), `125`-char path budget, structured privacy redaction, canonical legal digest verification, programmatic vector app icon (0 external `.ico` files), S08 token integrity & cross-account runtime-dir guard, update-feed allowlist + loopback SHA-256 download/tamper verification, and WinForms `100%–250%` multi-DPI layout checks. |
| **2. Local Hardware GPU & Standalone Benchmarks** | `python -O build_all.py` (with local D3D11 GPU) + standalone stress tests | • **Filter & BrushLab D3D11 GPU Suites**: HLSL compute passes, unified CPU+undo memory budget enforcement, generation-guarded async cancellation, VRAM dirty-tile eviction, and device-fault recovery.<br>• **Standalone Large-Scale Probes (not part of fast CI)**: `128–256 MiB` host hashing and `10,000`-file runtime receipt directory scans.<br>• Performance depends strongly on GPU model, canvas size, brush stamp size, and driver version — **no universal frame-rate guarantee is claimed**. |
| **3. Manual Real-Host Verification** | Per-target manual check on copied artwork | • Automated tests never launch proprietary host executables. Live host save/close/reopen round-trips, Wintab/TabletPC pen feel, multi-monitor `WM_DPICHANGED`, and live brush P95/P99 latency require manual verification on the target host build.<br>• Project/brush file non-modification (`ColorMix` avoiding `.sut`/`.clip` extensions) is verified by module tests and targeted checks, yet users should always test updates on copied project files first. |

- **Provenance & Release Readiness**: See [`PROVENANCE.md`](PROVENANCE.md) for non-library asset provenance items pending rights-holder sign-off.

---

## Building from Source (Windows x64)

### One-Command Full Build, Audit & Installer Packaging

Version defaults automatically to the root [`VERSION`](VERSION) file:

```powershell
python -O build_all.py
```

On headless CI runners without a Direct3D 11 hardware GPU:

```powershell
python -O build_all.py --skip-gpu-tests
```

Outputs are written exclusively under `out/` (git-ignored) and summarized in `out/build_all_report.json` (which records every stage explicitly as `PASS`, `FAIL`, `SKIPPED`, or `NOT_RUN`):

- `out/loader/AA_CSPPlusLoader.dll`
- `out/core/CSPPlusCore.dll`
- `out/brushlab/CSP_BrushLab.dll`
- `out/filters/dlls/SmoothFilter_*.dll` (31 plugins + `SmoothFilter_NativePasses.dll`)
- `out/zero_upstream_audit_report.json` (5-gate pre-package audit report)
- `out/release/CSP Tool PLUS-<version>-Setup.exe`, `latest.json`, `SHA256SUMS.txt`, sanitized `manifest.json`, `LICENSE`, `NOTICE`, `THIRD_PARTY_NOTICES.md`

### Release Hosting & Automated Tag Publishing

Pushing an annotated or lightweight `v<version>` tag (matching [`VERSION`](VERSION) in SemVer `MAJOR.MINOR.PATCH` format, e.g., `v1.0.0` or `v1.1.0`) triggers `.github/workflows/build.yml` to run the full clean build and pre-package gates, verify `SHA256SUMS.txt` + `latest.json`, publish the GitHub Release (attaching `Setup.exe`, `latest.json`, `SHA256SUMS.txt`, `manifest.json`, and legal files), and optionally publish the static `latest.json` mirror to GitHub Pages. Both the installer and the in-host `CSP Tool PLUS → Check for Updates...` menu check `releases/latest/download/latest.json` first and fall back to GitHub Pages with zero GitHub API rate limits.

### Optional Environment Variables

| Variable | Purpose |
| --- | --- |
| `VCVARS64_BAT` | Override auto-detected Visual Studio `vcvars64.bat` path |
| `FXC_EXE` | Override auto-detected Windows SDK `fxc.exe` path |
| `CSC_EXE` | Override auto-detected `.NET Framework` `csc.exe` path |
| `CSPPLUS_UDM_MSVCP140` | Optional path to a legacy `msvcp140.dll` for symbol-level CRT cross-checking |
| `CSPPLUS_TEST_REAL_HOSTS` | Optional semicolon-separated host EXE paths for read-only installer `--check` tests |
| `CSPPLUS_MIRROR_BASE_URL` | Optional HTTPS mirror base URL prepended to `asset.urls` when generating `latest.json` |

### Automated Pre-Package Release Gates (`build/audit_zero_upstream.py`)

1. **Source Isolation**: Scans source, header, assembly/include, script, manifest, and config files with file:line reporting and documented allowlist rationales.
2. **PE Export/Import & Binary String Audit**: Verifies exact 22 frozen exports on `CSPPlusCore.dll`, exact 1 export on `AA_CSPPlusLoader.dll`, 0 export forwarders, 0 legacy DLL imports, and 0 forbidden binary residual strings across all 35 DLLs.
3. **Binary Size Budget**: `CSPPlusCore.dll < 4 MB`, `AA_CSPPlusLoader.dll < 64 KB`.
4. **Runtime Compatibility**: Enforces `/D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR=1` (`_Mtx_init_in_situ`), `VirtualProtectEx` + `OpenProcess` support for packed hosts, and 0 static core imports in `CSP_BrushLab.dll`, `AA_CSPPlusLoader.dll`, and all 32 filters.
5. **Regression Suite**: Runs live `LoadLibraryExW` ABI smoke tests, Triglav ABI layout assertions, loader handshake/strict-path tests, exact-manifest core/UI/VHSV/UpdateChecker test suites (refusing stray executables), module tests (OKLab, CustomAdj JSON, TonalHooks), GPU filter/brush tests (with automatic D3D11 Debug Layer `debugLayer=1` pass when Windows Graphics Tools is installed, or explicit `SKIPPED` under `--skip-gpu-tests`), followed by installer packaging and 28 installer tests.

---

## Reporting Issues & Security

- **Bug Reports**: Use [`.github/ISSUE_TEMPLATE/bug_report.md`](.github/ISSUE_TEMPLATE/bug_report.md). Include your CSP Tool PLUS `packageVersion`, host check result (`Setup.exe --check --json "<path-to-host.exe>"`, copying `hostSha256`), GPU/driver, reproduction steps, and **minimal reviewed redacted logs only**.
- **Privacy Redaction**: `Setup.exe --report` redacts Windows user-profile names (`\` and `/`), UNC share hosts/shares (`\\<UNC_HOST>\<UNC_SHARE>`), and common artwork filenames (`<PROJECT>.clip`, `.psd`, etc.) by default in `report.json`, `events.jsonl`, summaries, and log tails, while storing a non-reversible `targetId` for local report correlation. Because custom folder names or third-party log lines may still contain personal names, **always inspect any excerpt before sharing publicly**, never pass `--full-unredacted` for public issues, and never upload raw artwork or host executables.
- **Security Vulnerabilities**: Follow [`SECURITY.md`](SECURITY.md) for private reporting instead of opening a public issue.
- **Contributing**: Run `python -O build_all.py` (or `--skip-gpu-tests` if headless) before submitting changes, keep assertions active under `/UNDEBUG`, and do not commit generated artifacts under `out/`.

---

## License & Third-Party Notices

License terms apply separately to each category of material:

1. **CSP Tool PLUS Project Code (Source & Binaries)** — Licensed under the [**PolyForm Noncommercial License 1.0.0**](LICENSE) (`SPDX: PolyForm-Noncommercial-1.0.0`, full text also viewable offline in Setup -> About and bundled alongside releases). Noncommercial use and noncommercial derivative works are permitted; **commercial use and commercial distribution of derivative works are prohibited without separate written permission from the rights holder.**
   ```text
   Required Notice: Copyright 2026 xxluer (https://github.com/FinderBGG/csp-tool-plus)
   ```
2. **Vendored Third-Party Open-Source Components** — Remain under their respective permissive upstream licenses (see [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) and [`third_party/minhook/LOCAL_MODIFICATIONS.md`](third_party/minhook/LOCAL_MODIFICATIONS.md)):
   - **MinHook v1.3.4** (`c3fcafdc...`, with documented local `src/hook.c` `VirtualProtectCompat` adaptation) + **HDE 32/64** — BSD-2-Clause.
   - **`ok_color.h`** (Björn Ottosson) — MIT License.
3. **User Artwork & Host Software** — This project's license governs only CSP Tool PLUS code and assets; it does not assert rights over your artwork or alter the license terms of any host painting application. If you have questions about commercial artwork production workflows or host software terms, consult the license text and qualified legal counsel.
4. **Asset Provenance**: See [`PROVENANCE.md`](PROVENANCE.md) for icon, ABI header, and profile provenance records.
