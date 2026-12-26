# CSP Tool PLUS developer guide

[Back to README (English)](../README.en-US.md) · [简体中文](DEVELOPMENT.zh-CN.md) · [Installer command line](#installer-command-line) · [Tests and reports](#tests-and-reports) · [Source map](#source-map)

If you just want to use the plug-in, get the [release installer](https://github.com/FinderBGG/csp-tool-plus/releases/latest). The build steps below are for development and testing.

## Build from source

On Windows x64, install these tools and open PowerShell at the repository root.

- Visual Studio 2022 or Build Tools with **Desktop development with C++**. The build uses `cl.exe`, `ml64.exe`, `link.exe`, and `rc.exe`.
- Windows 10 or 11 SDK with `fxc.exe` for shader compilation.
- .NET Framework 4.x with its `csc.exe` compiler, and Python 3.10 or later.

```powershell
python -m pip install --require-hashes -r requirements-release.txt
python -O build_all.py
```

Without a hardware Direct3D 11 adapter, replace the second command with `python -O build_all.py --skip-gpu-tests`. Hardware suites are marked `SKIPPED`. Release builds use [pinned dependencies](../requirements-release.txt) and read the version from [VERSION](../VERSION).

## Tests and reports

The [build script](../build_all.py) checks compatibility profiles, builds the loader, filters, brush engine, and core, then runs core and UI tests. Pre-package checks run before installer packaging and testing. Match the `build_id`, source digest, version, and arguments to the current run before reading the results.

| What to check | Where to look |
| --- | --- |
| Overall result | `overall_passed`, individual steps, and GPU suite status in `out/build_all_report.json` |
| Pre-package checks | `out/zero_upstream_audit_report.json` covers source isolation, DLL imports, exports and strings, binary size, runtime compatibility, and regression tests. |
| Installation and recovery | `out/installer-work/tests.log` covers upgrades, recovery, receipt matching, privacy, and bundled licenses. |
| Release files | `out/release/` contains the installer, `latest.json`, `manifest.json`, `SHA256SUMS.txt`, and license files. |

- **Offline tests** cover profile hashes, startup state, native UI, JSON parsing, CPU brush behavior, and simulated installs. Keep `/UNDEBUG` and the intentionally failing assertion control (`b03_negative_control_tests.cpp`) enabled. Run `python -O build/check_profiles.py` to check profiles alone.
- **Hardware tests** require a full build without the skip flag. Record the GPU, driver, input dimensions, preview times, and final pixel differences. With Windows Graphics Tools installed, check for `debugLayer=1` before reporting debug-layer results. Report large-file and 10,000-receipt stress tests separately.
- **Manual checks in the drawing app** cover pen pressure, undo, save and reopen, scaling across monitors, and brush latency. Use a copy of your artwork for these checks.

## Installer command line

Paste the full installer and app executable paths in PowerShell. This example checks compatibility and installation status. Setup may save local diagnostics when you provide an `--output` directory or an error occurs.

```powershell
$setup = (Read-Host 'Path to the installer .exe').Trim('"')
$app = (Read-Host 'Path to the drawing app .exe').Trim('"')
& $setup --check --json $app | Out-String
```

Check `supportState`, `dependenciesOk`, `verification`, and `pendingActionRequired`. Exit code 0 means the check ran successfully (including when a build is unsupported). For compatibility reports, include `packageVersion` and `hostSha256` after removing personal paths from the output.

Choose the one command you need in the same session. **Do not run the table as a sequence.** Before restoring or uninstalling, close the app and check the target path. An interrupted transaction can also set `pendingActionRequired`. Check `verification` and `trialNotice`. If `CSPPlus-pending.json` exists, recover the original install or uninstall first.

| Command | Purpose |
| --- | --- |
| `& $setup --check-update --json $app` | Check for updates. Read `currentHostSupportedInLatest` only when `currentHostKnown` is true. Omit `$app` to check the version alone. |
| `& $setup --report $app` | Export diagnostics. Inspect paths and project names before sharing. Keep `--full-unredacted` output private. |
| `& $setup --resume-monitor $app` | Restart the two-hour verification window. |
| `& $setup --confirm-keep $app` | Keep the installation and dismiss the pending prompt. You still need to test the plug-in in the app. |
| `& $setup --restore-trial $app` | Roll back a pending upgrade, or remove the plug-in for a pending first install. Refuses when an interrupted transaction (`CSPPlus-pending.json`) exists or when the installation is already verified or confirmed (use `--uninstall` instead). |
| `& $setup --uninstall $app` | Uninstall and restore the files that were present before the first installation. |

Setup selects a profile by the executable’s SHA-256 hash and blocks unknown builds by default. The `--allow-unsupported-trial` option explicitly opts into a trial installation on an unsupported build. The app remains unsupported. Protected folders may require Windows elevation. If Setup cannot launch the app as a standard user, open it manually.

After an interrupted installation or removal, keep `CSPPlus-pending.json`, `CSPPlus-install.json` and `CSPPlus-backups`. Close the app and repeat the original action. Keep files and logs if Setup reports a damaged backup. Setup creates `CSPMOD-Idle.ini` only when absent. It enables brush optimization, tracking and CPU acceleration. An unspecified GPU switch inherits the CPU setting. Catch-up is off. Without an INI, those options default to off in code.

## Source map

| Location | Responsibility |
| --- | --- |
| [loader](../loader/) · [include](../include/) | Validate the core path and interface, initialize, commit or abort, then record startup status. See `CspPlusExports.h` for the shared interface. |
| [core](../core/) · [profiles](../profiles/) | Check compatibility profiles and runtime conditions. An affected feature may switch to a fallback or turn off when a check fails. |
| [ui](../ui/) · [modules](../modules/) | Menus, settings, language, color adjustments, transforms, layers, Enhanced Blending, and export. Smooth filters replace matching items in the native `Filter` menu by default (`CSPPLUS_DUAL_FILTER_MENU=1` shows a side-by-side `Filter++` menu for developer comparison). |
| [filters](../filters/) · [brushlab](../brushlab/) | 31 smooth filters, native filter acceleration, and the separate brush engine. Most smooth filters and native passes fall back to WARP or CPU/native rendering; Lens Blur and GPU brush/perspective pipelines require hardware Direct3D 11. |
| [installer](../installer/) | Bilingual installer, command line, backups, recovery, startup verification, updates, and diagnostics. |
| [build](../build/) · [tests](../tests/) | Tool discovery, [pre-package checks](../build/audit_zero_upstream.py), and regression suites. See also the [brush test inventory](../brushlab/test_inventory.json). |

## Build options and releases

| Optional environment variable | Purpose |
| --- | --- |
| `VCVARS64_BAT`, `FXC_EXE`, `CSC_EXE` | Override the path to the corresponding tool. |
| `CSPPLUS_UDM_MSVCP140` | Point to a legacy `msvcp140.dll` for additional runtime symbol checks. |
| `CSPPLUS_TEST_REAL_HOSTS` | Supply a semicolon-separated list of app executables for installer compatibility checks. |
| `CSPPLUS_MIRROR_BASE_URL` | Add a candidate HTTPS asset URL to `latest.json`. Setup skips domains that do not pass `IsAllowedAssetUrl`, including arbitrary third-party mirrors. |
| `CSPPLUS_DUAL_FILTER_MENU` | Set to `1` at runtime to show a side-by-side `Filter++` menu for developer comparison. |

The [Windows workflow](../.github/workflows/build.yml) skips hardware GPU tests in CI. Pushing a `v<major>.<minor>.<patch>` tag matching `VERSION` triggers publishing. An initial `# heading` on the first line of [RELEASE_NOTES.md](../RELEASE_NOTES.md) becomes the title, while the remaining text becomes the body with live build size and SHA-256 injected at publish time (and plain-text bilingual highlights synced into `latest.json`). The workflow checks the hashes and feed before upload, then checks the installer URL. Verify the optional GitHub Pages deployment separately.

**Versions and filenames**　Both update checkers compare version numbers. Use a higher version and a new tag for a changed installer. GitHub converts spaces in this download name to dots. `SHA256SUMS.txt` retains the build filename with spaces. Hash the downloaded file and compare the value with the matching entry.

Review the current test results before submitting changes and keep generated files under `out/` out of version control. Include [LICENSE](../LICENSE), [NOTICE](../NOTICE), and [third-party notices](../THIRD_PARTY_NOTICES.md) with releases. See also the [local MinHook changes](../third_party/minhook/LOCAL_MODIFICATIONS.md) and [asset provenance](../PROVENANCE.md).
