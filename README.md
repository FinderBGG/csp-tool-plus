# CSP Tool PLUS

Independent Windows x64 performance, GPU rendering, and workflow enhancement suite for compatible illustration host applications, featuring a self-contained native C++/Direct3D 11/Direct2D architecture and a transactional multi-DPI installer.

> **Disclaimer**: CSP Tool PLUS is an independent, unofficial project and is not affiliated with, endorsed by, or sponsored by any host software vendor. This repository contains no host executables, no third-party SDK headers, and no external UI/rendering frameworks.

---

## Architecture

- **`AA_CSPPlusLoader.dll`** (`loader/`, ~15 KB pure C11): Minimal alphabetical plugin bootstrapper (`moduleKind = 0`, zero extra filter menu entries) that loads `CSPPlusCore.dll` from the host root directory, executes the two-phase `CSPPlus_Initialize` -> `CSPPlus_CommitInitialization` / `AbortInitialization` handshake, and writes atomic startup receipts for trial verification.
- **`CSPPlusCore.dll`** (`core/`, `ui/`, `modules/`, ~2.65 MB): Unified native core implementing:
  - Profile v2 host verification, runtime byte guards, RIP-relative data refs, and `VirtualProtectEx` fallback for packed hosts;
  - Transactional hook/patch engine (`CspPlusHooks`) with CrashGuard SafeMode isolation;
  - Native Win32 + Direct2D UI (`WorkTimeSettings`, `CspPlusMenu`, `OklabAdjustments` curves/hue-saturation dialogs, `NativeAboutDialog`, `NativeMessageBox`);
  - Companion & color subsystems: V-HSV precision color model, `Sai2Blend` vivid/deep blending modes (zero `.sut`/`.clip` pollution), smooth tonal live-preview hooks (HSV / Color Balance / Tone Curve / Levels / Gradient), Free Transform GPU preview, Canvas Flip, History Optimize, Scrollbar Hide, Brush Size HUD, Navigator Preview, Search Box Popup, Layer Label styling, TimeLapse export, and batch Apply Effects.
- **`CSP_BrushLab.dll`** (`brushlab/`): Isolated D3D11 compute + owned-CPU brush pipeline, VRAM tile pool, wet-mix GPU compositor, cursor outline, and stylus/mouse bridge (zero static import of `CSPPlusCore.dll`).
- **31 GPU Smooth Filters + `SmoothFilter_NativePasses.dll`** (`filters/`): Self-contained HLSL compute-shader filters compiled cleanly against the pure-C ABI header `include/TriglavAbi.h`.
- **Unified Installer** (`installer/`): Single-file `.NET Framework 4.x` WinForms installer with Per-Monitor V2 DPI scaling (100%–250% zero-clipping verified), atomic journaling, automatic pre-upgrade cleanup & byte-exact backup/rollback, and `TrialMonitor` startup auto-recovery.

---

## Repository Layout

```text
include/          Shared C/C++ contracts (CspPlusCoreApi.h, CspPlusExports.h, TriglavAbi.h, HostProfileV2.h)
loader/           AA_CSPPlusLoader.dll (pure C11)
core/             Core services, Profile v2 loader, VHSV & companion modules
ui/               Native Win32/D2D settings, menus & dialogs
modules/          Modular subsystems (brush_bridge, transform, color_preview, timelapse, effects_batch, custom_adj, tonal_hooks, sai2_blend)
filters/          31 SmoothFilter_* plugins + SmoothFilter_NativePasses (HLSL + D3D11)
brushlab/         CSP_BrushLab.dll GPU/CPU brush engine
installer/        Unified multi-DPI Setup.exe (C# WinForms)
profiles/         Verified Profile v2 host definitions & index.json
third_party/      Vendored MinHook + HDE 32/64 (BSD-2-Clause)
build/            Toolchain discovery, unified core assembly & 5-gate release audit
tests/            ABI layout, loader smoke, core/UI/VHSV & filter regression tests
build_all.py      Single-command end-to-end build, audit & packaging entry point
```

---

## Building from Source (Windows x64)

### Prerequisites

- **Windows 10 / 11 x64**
- **Visual Studio 2022+** (or Visual Studio Build Tools) with **Desktop development with C++** (`cl.exe`, `ml64.exe`, `link.exe`, `rc.exe`)
- **Windows 10 / 11 SDK** (`fxc.exe` for HLSL compute shaders)
- **.NET Framework 4.x** (`csc.exe`, built into Windows)
- **Python 3.10+** with dependencies installed:

```powershell
pip install -r requirements.txt
```

### One-Command Full Build, Audit & Installer Packaging

```powershell
python build_all.py --version 26w51c
```

On headless CI runners without a Direct3D 11 hardware GPU:

```powershell
python build_all.py --version 26w51c --skip-gpu-tests
```

Outputs are written exclusively under `out/` (git-ignored):

- `out/loader/AA_CSPPlusLoader.dll`
- `out/core/CSPPlusCore.dll`
- `out/brushlab/CSP_BrushLab.dll`
- `out/filters/dlls/SmoothFilter_*.dll` (31 plugins + `SmoothFilter_NativePasses.dll`)
- `out/zero_upstream_audit_report.json` (5-gate automated audit report)
- `out/release/CSP Tool PLUS-<version>-Setup.exe` & `SHA256SUMS.txt`

### Optional Environment Variables

| Variable | Purpose |
| --- | --- |
| `VCVARS64_BAT` | Override auto-detected Visual Studio `vcvars64.bat` path |
| `FXC_EXE` | Override auto-detected Windows SDK `fxc.exe` path |
| `CSC_EXE` | Override auto-detected `.NET Framework` `csc.exe` path |
| `CSPPLUS_UDM_MSVCP140` | Optional path to a legacy `msvcp140.dll` for symbol-level CRT cross-checking |
| `CSPPLUS_TEST_REAL_HOSTS` | Optional semicolon-separated host EXE paths for read-only installer `--check` tests |

---

## Release Gates (`build/audit_zero_upstream.py`)

Every build is verified against 5 automated gates:

1. **Source Isolation**: Scans all source/config files for forbidden legacy paths or third-party SDK residuals.
2. **PE Export/Import & Binary String Audit**: Verifies exact 20 frozen exports on `CSPPlusCore.dll`, exact 1 export on `AA_CSPPlusLoader.dll`, 0 export forwarders, 0 legacy DLL imports, and 0 residual third-party framework strings across all 35 DLLs.
3. **Binary Size Budget**: `CSPPlusCore.dll < 4 MB`, `AA_CSPPlusLoader.dll < 64 KB`.
4. **Runtime Compatibility**: Enforces `/D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR=1` (`_Mtx_init_in_situ`), `VirtualProtectEx` + `OpenProcess` support for packed hosts, and 0 static core imports in `CSP_BrushLab.dll`, `AA_CSPPlusLoader.dll`, and all 32 filters.
5. **Regression Suite**: Runs live `LoadLibraryExW` ABI smoke tests, Triglav ABI layout assertions, loader handshake tests, 19 core/UI/VHSV test suites, module tests (OKLab Win32/D2D, CustomAdj JSON, TonalHooks), GPU filter/brush tests, and 12 installer tests (including multi-DPI zero-clipping verification).

---

## Third-Party Notices & License

- **License**: Licensed under the [**PolyForm Noncommercial License 1.0.0**](LICENSE) (`SPDX: PolyForm-Noncommercial-1.0.0`). Noncommercial use and modifications are permitted; commercial use and commercial distribution of derivative works are prohibited.
- **Required Notice**:
  ```text
  Required Notice: Copyright 2026 xxluer (https://github.com/FinderBGG/csp-tool-plus)
  ```
- **Third-Party Notices**: Vendored third-party components are documented in [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) (MinHook + HDE 32/64 under BSD-2-Clause, `ok_color.h` under MIT).
