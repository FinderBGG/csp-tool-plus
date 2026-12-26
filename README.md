<div align="center">

<img src="assets/branding/csp-tool-plus-icon.png" alt="CSP Tool PLUS" width="144" height="144" />

# CSP Tool PLUS

[简体中文](README.zh-CN.md) · **English**

Unofficial Windows Performance & Workflow Enhancement Plug-in for **CLIP STUDIO PAINT** and **UDM PAINT PRO**

[![release](https://img.shields.io/github/v/release/FinderBGG/csp-tool-plus?style=flat&label=release&color=2ea043)](https://github.com/FinderBGG/csp-tool-plus/releases/latest)
[![stars](https://img.shields.io/github/stars/FinderBGG/csp-tool-plus?style=social)](https://github.com/FinderBGG/csp-tool-plus/stargazers)
[![downloads](https://img.shields.io/github/downloads/FinderBGG/csp-tool-plus/total?style=flat&label=downloads&color=2ea043)](https://github.com/FinderBGG/csp-tool-plus/releases)
![platform](https://img.shields.io/badge/platform-Windows%2010%2F11%20x64-0e8a9c?style=flat)
[![license](https://img.shields.io/badge/license-PolyForm--Noncommercial--1.0.0-4c566a?style=flat)](LICENSE)

Preview GPU filters live as you drag, flip the canvas around your brush tip, accelerate tonal adjustments, transforms, and brushes, or apply an effects group to multiple layers in one step.

[Download Latest](https://github.com/FinderBGG/csp-tool-plus/releases/latest) · [Features](#current-release-features) · [Compatibility & Install](#compatibility-and-installation) · [Update & Uninstall](#update-or-uninstall) · [FAQ](#faq) · [Developer Guide](docs/DEVELOPMENT.md)

</div>

## Current release features

| Feature | What you can do |
| --- | --- |
| Color adjustments | Preview curves, levels, color balance, hue and saturation as you edit. |
| Smooth filters | Preview 31 GPU-accelerated filters, including Lens Blur, Radial Blur and Rotation Blur. Confirm to render at full quality. Some built-in filters also use the GPU. |
| Smooth Transform | Preview Scale/Rotate and Free Transform as you drag. The app resumes normal rendering on confirm or cancel. GPU perspective preview is CSP-only. |
| Smart Flip | Flip the view or canvas around the brush tip, canvas center or window center. Adjust how often the shortcut repeats when held. |
| Color picking and mixing | Switch between HSV and V-HSV on the square wheel. Hover over the Color Mixing palette to use undo, redo, clear, fill and zoom shortcuts. Enhanced Blending adds Vivid, Deep, edge blur and transparent-pixel normalization without changing file formats. |
| Blend mode preview | Hover to compare layer blending modes without adding undo steps. The plug-in provides this on CSP 5.0.4, CSP 5.1.5 and UDM PAINT PRO 4.0.5. CSP 5.2.0 and 5.2.1 use native preview. |
| Apply Effects Group | Apply an unlocked, nonempty `EFFECTS` or `后期` folder to eligible layers below it in the same parent, including layers inside subfolders. The original folder is hidden and locked. Undo the batch in one step. |
| Brush Quick HUD | Hold `Ctrl + Alt` by default to adjust brush size, opacity and density near the cursor. Customize the position and modifier combination. |
| Navigator and palettes | View live, grayscale or color-profile previews in the Navigator. Expand narrow search boxes, hide scrollbars per palette and customize layer labels and work time. |
| Timelapse export | Set custom export duration and resolution, use the extra 16:10 aspect ratio preset, and preview the output dimensions. |
| Brush optimization | When Setup creates a new settings file, brush-tip tracking and CPU and GPU acceleration start on. Stroke catch-up starts off. Existing settings are kept. Adjust options individually or use the master switch in Tool Settings. |

**Where do I start?** Open **CSP Tool PLUS → Tool Settings** to turn features on or off. Accelerated filters replace matching items in the existing **Filter** menu by default. Grayed-out options are unavailable in your current setup.

## Compatibility and installation

CSP Tool PLUS runs on **64-bit Windows 10 and 11**. Version 1.0.0 includes profiles for the standard builds below. Feature availability varies by build.

| Drawing app | Standard builds with profiles |
| --- | --- |
| CLIP STUDIO PAINT | 5.2.1, 5.2.0, 5.1.5, 5.0.4 |
| UDM PAINT PRO (优动漫 PAINT PRO) | 4.0.5 |

Regional builds can share a version number but have different executables. Setup checks the SHA-256 hash of the selected `.exe`. Use **Check Compatibility** to confirm support for your copy.

1. **Save and back up your work**, then quit the drawing app completely.
2. Open the [latest release](https://github.com/FinderBGG/csp-tool-plus/releases/latest). Under **Assets**, download the file ending in `-Setup.exe`.
3. Run Setup, select the drawing app’s main `.exe` file, and click **Check Compatibility**. Setup blocks unsupported builds by default.
4. If supported, click **Install**. Launch the app within **15 minutes** of installation or upgrade and leave it running for at least **10 seconds** after it is ready. If the app never starts, Setup may roll back automatically.
5. Open a copy of a project. Draw a few strokes, try Undo, then save, close, and reopen the copy. Check the result before working on the original.

## Update or uninstall

- **Check for updates** manually. In **CSP Tool PLUS → Check for Updates**, use the release page button to open your browser. In Setup, click **Update**. If a newer version is found, click **Download & Launch**. Setup checks SHA-256 before launching it.
- **Upgrade** by closing the app, selecting the same executable in the new installer and clicking **Check Compatibility**, then **Install**. If an earlier 1.0.0 build reports that it is up to date and you need CSP 5.0.4 support, download the installer again from the [1.0.0 release page](https://github.com/FinderBGG/csp-tool-plus/releases/tag/v1.0.0).
- **Uninstall** — Close the app, select the original executable in Setup, and click **Uninstall**. Setup removes the plug-in and restores the files that were in place before installation. It keeps your settings (`CSPMOD-Idle.ini`), backups, and diagnostic logs.

## FAQ

<details>
<summary>Which runtime do I need? Is a dedicated GPU required?</summary>

Setup needs .NET Framework 4.x. If it reports a missing Visual C++ runtime, install the [Microsoft Visual C++ x64 Redistributable](https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist?view=msvc-170) and check compatibility again.

A Direct3D 11 hardware GPU is recommended. Most smooth filters can fall back to Direct3D 11 software rendering (WARP) or the app’s native path when hardware acceleration is unavailable, though previews may slow down on large canvases or large blur radii. Lens Blur and GPU acceleration for perspective transform and brushes require a hardware Direct3D 11 GPU.

</details>

<details>
<summary>How do I recover from interrupted startup verification or installation?</summary>

- **Closed the app too soon?** If Setup says the app was ready but closed before 10 seconds elapsed, reopen it and wait at least 10 seconds after it finishes loading.
- **Startup failed?** If the plug-in fails to initialize or exits before becoming ready, Setup attempts to roll back after the app exits (to the previous version on upgrade, or a clean removal on first install). Check the result in Setup and keep your backups and logs.
- **Monitoring stopped or the two-hour window expired?** Select the app again and click **Check Compatibility**. Choose **Resume Monitor** to retry or **Keep / Restore… → Confirm & Keep** to keep the current installation. To remove the plug-in, cancel the dialog and click **Uninstall** in the main window.
- **Lost power during installation or removal?** Close the app and repeat the same Install or Uninstall action. Leave `CSPPlus-pending.json`, `CSPPlus-install.json`, and the `CSPPlus-backups` folder in place for recovery.
- **Need the previous version?** Check compatibility first. Only use the [trial rollback command](docs/DEVELOPMENT.md#installer-command-line) while an upgrade is still awaiting verification, with no interrupted transaction and the app closed (already verified or confirmed installations are refused). On a pending first install it removes the plug-in; a normal uninstall restores the pre-install state.

</details>

<details>
<summary>How do I change the language or open the brush panel?</summary>

Go to **CSP Tool PLUS → Tool Settings → Global Switches → Language**, choose System, 简体中文, or English, and click **OK** to save. The top-level menu name changes the next time the app starts. In Setup, you can also switch language at the bottom-left of **About**.

Hold `Ctrl + Alt` by default or choose **CSP Tool PLUS → Brush Quick HUD**. On the **Brush Quick HUD** page in Tool Settings, change or disable the modifier shortcut. Set the nine-point anchor and offsets separately.

</details>

## Feedback and license

- [Report an issue](https://github.com/FinderBGG/csp-tool-plus/issues/new?template=bug_report.md) with the plug-in version, compatibility result, GPU details, and steps to reproduce. Check logs for personal names, paths, and project titles. Keep artwork, app executables, and unredacted logs private.
- Follow the [security policy](SECURITY.md) to report vulnerabilities privately. For build instructions, tests, and release history, see the [developer guide](docs/DEVELOPMENT.md) and [releases](https://github.com/FinderBGG/csp-tool-plus/releases).

CSP Tool PLUS is independent of the drawing app vendors. They do not sponsor or endorse it. The plug-in changes how parts of the app behave at runtime. This repository does not include the drawing apps.

The source and binaries are licensed under [PolyForm Noncommercial 1.0.0](LICENSE). The project claims no rights to your artwork. See the [copyright notice](NOTICE), [third-party licenses](THIRD_PARTY_NOTICES.md), and [asset provenance](PROVENANCE.md).

```text
Required Notice: Copyright 2026 xxluer (https://github.com/FinderBGG/csp-tool-plus)
```
