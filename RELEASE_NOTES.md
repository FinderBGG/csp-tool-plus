# CSP Tool PLUS 1.0.0 — Initial Release

## Tested Supported Host Versions (Standard Unpacked Windows x64)

- **CLIP STUDIO PAINT 5.2.1** (Windows x64, standard unpacked)
- **CLIP STUDIO PAINT 5.2.0** (Windows x64, standard unpacked)
- **CLIP STUDIO PAINT 5.1.5** (Windows x64, standard unpacked)
- **CLIP STUDIO PAINT 5.0.4** (Windows x64, standard unpacked)
- **UDM PAINT PRO 4.0.5** (优动漫 PAINT PRO 4.0.5, Windows x64, standard unpacked)

> Packed builds are not included in the list above. Final compatibility is always determined strictly by exact executable SHA-256 matching via Setup's **Check Compatibility**.

---

## Highlights

### 1. Launcher-Style Update Checker & Zero-Telemetry Release Hosting
- **In-Host Menu (`CSP Tool PLUS` → `Check for Updates...` / `清漆层` → `检查更新(U)...`)**: Frameless rounded Direct2D dialog matching the modern launcher aesthetic (programmatic `C+` vector badge, automatic dark/light theme sync, status pill badges, smooth animated checking indicator, **Check Again** retry, and full-pill actions). Triggered strictly on manual user click (never on startup or timers), dynamically loads `System32\winhttp.dll` over TLS 1.2/1.3 with manual redirect allowlisting, and opens only verified official GitHub Releases URLs in your browser without downloading or executing binaries inside the host painting process.
- **Unified Installer (`Setup.exe`)**: Includes an **Update** button in the GUI and `--check-update [--json] [<optional-host.exe>]` in the CLI. Queries the static HTTPS release feed (`latest.json`) with automatic GitHub Releases / GitHub Pages fallback, checks local host-hash support without uploading your host hash, and performs strict **size + PE header + SHA-256** verification before launching an updated installer.

### 2. Global Bilingual (English / Simplified Chinese) Plugin & Installer UI
- **In-Host Language Switcher**: New global **Language / 界面语言** selector (`System (Auto)` / `简体中文` / `English`, saved to `[UI] Language` in `CSPMOD-Idle.ini`) inside **Tool Settings → Global Switches** with instant live preview across Settings (both native host Preferences and Win32 fallback), About, Check for Updates, Brush Quick HUD, Layer Labels, Navigator, Timelapse, V-HSV, and plugin menus.
- **Multi-DPI Zero-Clipping Layout & Windows-Spec Explorer Icon**: Bilingual UI verified across `96–240 DPI` in C++ unit tests and `100%–250%` DPI in the WinForms installer, paired with a 100% programmatic vector application icon embedded as a 10-size Windows-spec `.ico` (`16/20/24/32/40/48/64/96/128 px` uncompressed 32-bpp DIB + AND mask, plus `256 px` PNG) and cross-linked bilingual documentation (`README.md` / `README.zh-CN.md` and `docs/DEVELOPMENT.md` / `docs/DEVELOPMENT.zh-CN.md`).

### 3. Transactional Installer Hardening & Safe Recovery
- **Single-Transaction Atomic Upgrades & Rollback**: Journaled upgrades (`CSPPlus-pending.json`) retire outdated files from earlier releases while preserving original pre-install baselines, user settings (`CSPMOD-Idle.ini`), and logs. Post-commit cleanup errors are explicitly distinguished (`committed_post_error`) rather than misreported as rollbacks.
- **Startup Verification & Recovery**: Handles quick normal exits (`exited_early_retry`), expired/interrupted 2-hour monitors (`--resume-monitor`, `--confirm-keep`, `--restore-trial`), cross-account UAC runtime-directory probing, and medium-integrity token verification before de-elevated host launch.
- **Privacy-Redacted Diagnostics**: `Setup.exe --report` redacts Windows user-profile names, UNC hosts/shares, and common artwork filenames by default while keeping stable local `targetId` correlation.

### 4. Clean Core, GPU Filters & Brush Engine Reliability
- **Clean Zero-Upstream Architecture**: Unified `CSPPlusCore.dll` (< 3 MB, exact 22 frozen C exports), minimal `AA_CSPPlusLoader.dll` (19 KB), isolated `CSP_BrushLab.dll`, and 31 GPU Smooth Filters + `SmoothFilter_NativePasses.dll`.
- **D3D11 Correctness & Memory Budgets**: Verified with D3D11 Debug Layer (`debugLayer=1`, 0 errors/warnings/live object leaks), unified CPU+undo memory limits, generation-guarded async cancellation, and device-fault recovery.
- **Strict Parsing & Security Gates**: Hardened JSON parsers with locale-independent number parsing and strict UTF-8 / surrogate validation across Core, BrushLab, and Custom Adjustments; automated 5-gate zero-upstream pre-package audit (`38/38` pre-package regression suites + `28/28` installer tests).

---

## Included Release Assets

- `CSP Tool PLUS-1.0.0-Setup.exe` — Unified Windows x64 installer (GUI + CLI)
- `latest.json` — Sanitized static update manifest for automated update checking
- `SHA256SUMS.txt` — Canonical LF SHA-256 checksums for release verification
- `manifest.json` — Sanitized component manifest (hashes, sizes, and test summary)
- `LICENSE`, `NOTICE`, `THIRD_PARTY_NOTICES.md` — Full legal and third-party open-source notices

---

## Quick Start & Safety Checklist

1. **Verify integrity (optional, recommended)**:
   ```powershell
   certutil -hashfile "CSP Tool PLUS-1.0.0-Setup.exe" SHA256
   ```
   Compare the output against `SHA256SUMS.txt`.
2. **Save all open artwork and close your host application completely.**
3. **Run a read-only compatibility check first**:
   - GUI: Open `CSP Tool PLUS-1.0.0-Setup.exe`, select your host executable, and click **Check Compatibility**.
   - CLI: `Setup.exe --check --json "<path-to-host.exe>"`
   - Compatibility is verified strictly by exact executable SHA-256 match; unsupported hosts are blocked by default without modifying files.
4. **Test on copied project files** (including save, close, and reopen) before using in production.

---

## License

- **CSP Tool PLUS** source and binaries are licensed under the **PolyForm Noncommercial License 1.0.0** (`PolyForm-Noncommercial-1.0.0`, noncommercial use and noncommercial derivative distribution only).
- Bundled third-party open-source components (**MinHook v1.3.4 + HDE 32/64** under BSD-2-Clause, and **`ok_color.h`** under MIT) remain under their respective permissive licenses. See `THIRD_PARTY_NOTICES.md` for full texts.
