# CSP Tool PLUS 26w51c — Unified Clean Release, Hardened Installer & Update System

## Highlights

### 1. Zero-Telemetry Manual Update Check & Static Release Hosting
- **Unified Installer (`Setup.exe`)**: Added an **Update** button in the GUI and `--check-update [--json] [<optional-host.exe>]` in the CLI. Checks the static HTTPS release feed (`latest.json`) with automatic GitHub Releases / GitHub Pages fallback, checks local host-hash support without uploading your host hash, and supports in-installer download with strict **size + PE header + SHA-256** verification before launching the new installer.
- **In-Host Menu (`清漆层` → `检查更新(U)...`)**: Triggered strictly on manual user click (never on startup or background timers). Dynamically loads `System32\winhttp.dll` on demand over TLS 1.2/1.3 with manual redirect validation and an official-host allowlist, renders a host-themed DPI-aware dialog, and opens only verified GitHub Releases URLs in your browser without downloading or executing binaries inside the host painting process.

### 2. Transactional Installer Hardening & Multi-DPI Bilingual UI
- **Single-Transaction Atomic Upgrades & Rollback**: Journaled upgrades (`CSPPlus-pending.json`) retire outdated files from earlier releases while preserving original pre-install baselines, user settings (`CSPMOD-Idle.ini`), and logs. Post-commit cleanup errors are explicitly distinguished (`committed_post_error`) rather than misreported as rollbacks.
- **Startup Verification & Recovery**: Handles quick normal exits (`exited_early_retry`), expired/interrupted 2-hour monitors (`--resume-monitor`, `--confirm-keep`, `--restore-trial`), cross-account UAC runtime-directory probing, and medium-integrity token verification before de-elevated host launch.
- **Bilingual (English / Chinese) Multi-DPI UI**: Automatic OS language detection with instant in-About language toggle, Per-Monitor V2 layout verified across `100%–250%` DPI, and a 100% programmatic vector application icon (zero external `.ico` dependencies).
- **Privacy-Redacted Diagnostics**: `Setup.exe --report` redacts Windows user-profile names, UNC hosts/shares, and common artwork filenames by default while keeping stable local `targetId` correlation.

### 3. Core, GPU Filters & Brush Engine Reliability
- **Clean Zero-Upstream Architecture**: Unified `CSPPlusCore.dll` (< 3 MB, exact 22 frozen C exports), minimal `AA_CSPPlusLoader.dll` (19 KB), isolated `CSP_BrushLab.dll`, and 31 GPU Smooth Filters + `SmoothFilter_NativePasses.dll`.
- **D3D11 Correctness & Memory Budgets**: Verified with D3D11 Debug Layer (`debugLayer=1`, 0 errors/warnings/live object leaks), unified CPU+undo memory limits, generation-guarded async cancellation, and device-fault recovery.
- **Strict Parsing & Security Gates**: Hardened JSON parsers with locale-independent number parsing and strict UTF-8 / surrogate validation across Core, BrushLab, and Custom Adjustments; automated 5-gate zero-upstream pre-package audit (`38/38` pre-package regression suites + `28/28` installer tests).

---

## Included Release Assets

- `CSP Tool PLUS-26w51c-Setup.exe` — Unified Windows x64 installer (GUI + CLI)
- `latest.json` — Sanitized static update manifest for automated update checking
- `SHA256SUMS.txt` — Canonical LF SHA-256 checksums for release verification
- `manifest.json` — Sanitized component manifest (hashes, sizes, and test summary)
- `LICENSE`, `NOTICE`, `THIRD_PARTY_NOTICES.md` — Full legal and third-party open-source notices

---

## Quick Start & Safety Checklist

1. **Verify integrity (optional, recommended)**:
   ```powershell
   certutil -hashfile "CSP Tool PLUS-26w51c-Setup.exe" SHA256
   ```
   Compare the output against `SHA256SUMS.txt`.
2. **Save all open artwork and close your host application completely.**
3. **Run a read-only compatibility check first**:
   - GUI: Open `CSP Tool PLUS-26w51c-Setup.exe`, select your host executable, and click **Check Compatibility**.
   - CLI: `Setup.exe --check --json "<path-to-host.exe>"`
   - Compatibility is verified strictly by exact executable SHA-256 match; unsupported hosts are blocked by default without modifying files.
4. **Test on copied project files** (including save, close, and reopen) before using in production.

---

## License

- **CSP Tool PLUS** source and binaries are licensed under the **PolyForm Noncommercial License 1.0.0** (`PolyForm-Noncommercial-1.0.0`, noncommercial use and noncommercial derivative distribution only).
- Bundled third-party open-source components (**MinHook v1.3.4 + HDE 32/64** under BSD-2-Clause, and **`ok_color.h`** under MIT) remain under their respective permissive licenses. See `THIRD_PARTY_NOTICES.md` for full texts.
