# Asset & Compatibility Material Provenance (`PROVENANCE.md`)

This document records the origin, generation workflow, checksums, distribution scope, and review status of non-third-party-library materials included in **CSP Tool PLUS** (UI icon assets, interoperability ABI header, and host compatibility profiles).

> **Note on Verification Rigor**: Automated source-string scanning (`build/audit_zero_upstream.py`) is an engineering hygiene gate and is **not** treated as legal proof of independent development or intellectual property clearance. Items marked **Pending Owner / Counsel Review** require formal sign-off by the project rights holder before any public distribution.

---

## Provenance Summary Matrix

| Repository Path | Category | Size / SHA-256 | Authorship & Origin Summary | Applicable License / Terms | Review Status |
| --- | --- | --- | --- | --- | --- |
| `modules/color_mix/ColorMixIcons.h` & `assets/color_mix_icons/` | Monochrome UI alpha masks (6 arrays: 18/36/72 px × Vivid/Deep) + 8 original master PNGs + generator | Header: `57,442 B`<br>`db98f198b239cc696a18cf8b4b5015695ef7a91ab5313c75a1b6d699fce0b49d` | Original project concept (`C1_arcs_sparkle`): dual 4-point sparkle (Vivid) and 3-tier concentric quarter-arc rounded tile (Deep). All 8 master PNGs (`18/36/72/256 px` × Vivid/Deep) and deterministic zero-dependency generator `assets/color_mix_icons/generate_color_mix_icons.py` are archived in-repo and verified byte-for-byte. Zero pixels extracted from any host or third-party application. | Project code (`PolyForm-Noncommercial-1.0.0`) | **Masters Archived & Verified** (awaiting final rights-holder signature) |
| `assets/branding/csp-tool-plus-icon.png`, `core/BrandIcon64.h`, `installer/SetupProgrammaticIcon.cs`, `installer/SetupBrand.cs` | Project brand icon, installer EXE icon & README emblem | Master PNG: `337,885 B`<br>`a37755d16f7d4d215ca28ff4bab4e6666aecc9c725dc0f1bc9da8c574a2dff0f`<br>Core BGRA64: `64,964 B`<br>`1d71b7b232cb36599cfddba0fe1004e390e0c90e89575450f4e63f9bd9fcf010` | Project-owned transparent rounded-squircle paintbrush brand icon archived as a 512×512 master PNG (`0` `.ico` files in repo). Embedded into `Setup.exe` for runtime window/header graphics and compiled at build time into a 10-size Windows-spec `/win32icon` (`16/20/24/32/40/48/64/96/128 px` uncompressed 32-bpp DIB + AND mask, plus `256 px` PNG), with a 64×64 premultiplied BGRA header used by the in-host Direct2D update dialog and a programmatic vector fallback. | Project asset (`PolyForm-Noncommercial-1.0.0`) | **Cleared (Project Brand Asset)** |
| `include/TriglavAbi.h` | Pure-C x64 interoperability ABI header | `28,651 B`<br>`3ec73eb5d7ad430473b81083d60418d6a3413bfac1645183f0fa145f9f488e53` | Independently written pure-C11/C++20 x64 Windows binary-interface structure and selector declarations required for plug-in entrypoint interoperability; verified by compile-time layout assertions (`tests/triglav_abi_layout_tests.cpp`). Contains no vendor copyright notices or vendor header files. | Project code (`PolyForm-Noncommercial-1.0.0`) | **Pending Owner / Counsel Review** (confirm interoperability & host EULA scope per jurisdiction) |
| `profiles/index.json` & `profiles/*.json` | Host Profile v2 compatibility metadata | LF-canonicalized JSON (`build/check_profiles.py` 6/6 verified) | Runtime interoperability metadata: target executable SHA-256 identifiers, RVAs, RIP-relative data references, structure offsets, and short byte-guard prefixes used solely for exact-match safety gating. Contains no host executables or substantial host code. | Project metadata (`PolyForm-Noncommercial-1.0.0`) | **Pending Owner / Counsel Review** (verify applicable host software EULA terms before public release) |

---

## Detailed Records

### 1. `modules/color_mix/ColorMixIcons.h` & `assets/color_mix_icons/`

- **Visual Design**:
  - **Vivid** (`kIconVividAlpha18` / `36` / `72`): Frameless dual 4-point sparkle icon (`assets/color_mix_icons/vivid_{18,36,72,256}x*.png`).
  - **Deep** (`kIconDeepAlpha18` / `36` / `72`): Three-tier concentric quarter-arc rounded tile (`assets/color_mix_icons/deep_{18,36,72,256}x*.png`).
  - `kMonoIconRgb = 77u` (`#4D4D4D`) represents a neutral monochrome mask tint convention rather than copyrighted artwork.
- **Archived Original Masters & Checksums**:
  - `assets/color_mix_icons/vivid_18x18.png` (`349 B`, `4d92a13a2db745d3a5396845362c2775e7d196c4f560478224462d94e006cffa`)
  - `assets/color_mix_icons/vivid_36x36.png` (`721 B`, `53869b06695a43fd4e414f3d877970b187baeb0fec4a6a53a1e6066eed16db5a`)
  - `assets/color_mix_icons/vivid_72x72.png` (`1,432 B`, `055934df27376704eb344aaaca71434939751c730bd48f55fb6431223b1d9faa`)
  - `assets/color_mix_icons/vivid_256x256.png` (`4,277 B`, `7ba676fccfef4c79a669212838e056f9930b45afc31793155b459947a18cae58`)
  - `assets/color_mix_icons/deep_18x18.png` (`258 B`, `168912c04ce9f29d04bda30ec406c62cafae7a8c9fd7d333b668c57cc6600dc4`)
  - `assets/color_mix_icons/deep_36x36.png` (`447 B`, `6a0cb86860407e322cd99c62161e183101edfd469a160909432bc88cf61a93fc`)
  - `assets/color_mix_icons/deep_72x72.png` (`839 B`, `52ca9c7fbb33b4640a5ecb151e923ff56cfc7a64b13fd5ed43c46a2023a8404b`)
  - `assets/color_mix_icons/deep_256x256.png` (`3,369 B`, `8d58665a3bbd32479d4e54d08cabffc9a5ea2db8517760a62922e5957afeb1f1`)
- **Deterministic Reproduction**:
  - Run `python -O assets/color_mix_icons/generate_color_mix_icons.py --verify` (also enforced in `build/audit_zero_upstream.py`) to confirm `modules/color_mix/ColorMixIcons.h` matches the 6 archived master PNGs byte-for-byte with zero external dependencies.

### 2. Project Brand Icon & EXE Icon (`assets/branding/csp-tool-plus-icon.png`, `core/BrandIcon64.h`, `installer/SetupProgrammaticIcon.cs`, `installer/SetupBrand.cs`)

- **Disposition**: Any external/unattributed `.ico` asset has been permanently removed from the repository and is blocked by automated build gates (`installer/build_unified.py` and `build/audit_zero_upstream.py`).
- **Asset & Build Pipeline**: The project-owned 512×512 transparent rounded-squircle brand icon (`assets/branding/csp-tool-plus-icon.png`) is embedded as a managed resource (`brand-icon.png`, `IconSource = "embedded brand png"`) in `Setup.exe` for the window/header logo and compiled at build time into the 10-size Windows-spec `.ico` (`16/20/24/32/40/48/64/96/128 px` uncompressed 32-bpp DIB + 1-bpp AND mask, plus `256 px` PNG) via `/win32icon`, verified by `installer/build_unified.py` (`verify_exe_win32_icon`) and `installer/Tests.cs` (`10_BrandAndThemeAndNotices`). A 64×64 premultiplied BGRA copy (`core/BrandIcon64.h`) is rendered in the in-host Direct2D update dialog (`core/UpdateChecker.cpp`), with the programmatic vector badge kept only as an internal fallback.

### 3. `include/TriglavAbi.h`

- **Design Basis**: Pure-C x64 Windows ABI struct definitions, calling-convention signatures, and numeric selector constants authored from scratch for plug-in binary interoperability.
- **Verification**: `tests/triglav_abi_layout_tests.cpp` enforces compile-time `static_assert` checks on struct sizes, field offsets, and selector constants.
- **Distribution Scope**: Used at build time only by `loader/`, `filters/`, and `brushlab/`; not shipped as a standalone SDK.
- **Open Action**: Confirm interoperability-header legal review under applicable regional laws and host software terms.

### 4. `profiles/index.json` & `profiles/*.json`

- **Generation & Integrity Workflow**:
  - Profile v2 JSON files are produced from offline PE analysis and verification, merged into single per-host profile files, canonicalized to Unix LF line endings (`.gitattributes`), and verified via `python -O build/check_profiles.py`.
  - No host executables, proprietary resources, or decompiled host code are stored or redistributed.
- **Distribution Scope**: Embedded inside `Setup.exe` payload and deployed to `<HostDir>\profiles\` for runtime SHA-256 and byte-guard verification; supported standard host builds are documented in `README.md` / `README.zh-CN.md`, while the installer UI reports only exact SHA-256 support status (`Supported` / `Unsupported`).
- **Open Action**: Owner/legal review of applicable host EULA terms prior to public release.
