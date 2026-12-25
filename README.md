# CSP Tool PLUS

**English** · [简体中文](README.zh-CN.md)

CSP Tool PLUS is an unofficial Windows plug-in for **CLIP STUDIO PAINT** and **UDM PAINT PRO**. Preview filters as you drag a slider, flip the canvas around your brush tip, or apply a group of effects to several layers in one step.

**[Download the installer](https://github.com/FinderBGG/csp-tool-plus/releases/latest)** · [Compatibility and installation](#compatibility-and-installation) · [Update or uninstall](#update-or-uninstall) · [FAQ](#faq) · [Developer guide](docs/DEVELOPMENT.md)

## Current release features

| Feature | What you can do |
| --- | --- |
| Color adjustments | Preview curves, levels, color balance, hue/saturation, and other tonal adjustments as you edit. |
| Smooth filters | Preview 31 GPU-accelerated filters (including Lens Blur, Radial Blur, and Rotation Blur) plus accelerated built-in filters. Full-quality rendering runs when you confirm. |
| Smooth Transform | See live previews while dragging handles in Scale/Rotate and Free Transform, restoring native quality on confirm or cancel (GPU perspective preview is CLIP STUDIO PAINT only). |
| Smart Flip | Flip the view or canvas around the brush tip, canvas center, or window center, with an adjustable key-hold repeat interval. |
| Color picking and mixing | Switch between HSV and V-HSV on the square color wheel; use undo, redo, clear, fill, and zoom while hovering the Color Mixing palette; and enable Enhanced Blending (Vivid/Deep mixing, edge blur, normalize transparent) without altering file formats. |
| Blend mode preview | Hover over layer blending modes to compare them without adding undo steps (for CLIP STUDIO PAINT 5.1.5 and UDM PAINT PRO 4.0.5; 5.2+ uses native hover preview). |
| Apply Effects Group | Apply an unlocked `EFFECTS` / `后期` folder to eligible layers below it in the same parent group. Undo the whole batch in one step. |
| Brush Quick HUD | Adjust brush size, opacity, flow, and other settings near the cursor. Hold `Ctrl + Alt` by default, or customize the position and trigger keys. |
| Navigator and palettes | View live, grayscale, or color-profile previews in the Navigator, expand narrow palette search boxes, hide per-palette scrollbars, and optionally customize layer labels and work time. |
| Timelapse export | Set custom export duration and resolution, use the extra 16:10 aspect ratio preset, and preview the output dimensions. |
| Brush optimization | Use brush-tip tracking, independent CPU and GPU acceleration, and optional stroke catch-up. Fresh Setup installs pre-enable tracking and acceleration (catch-up off); disable everything anytime via the master switch. |

**Where do I start?** Open **CSP Tool PLUS → Tool Settings** to turn features on or off. Accelerated filters replace matching items in the existing **Filter** menu by default. Grayed-out options are unavailable in your current setup.

## Compatibility and installation

CSP Tool PLUS runs on **64-bit Windows 10 and 11**. Version 1.0.0 was tested with these standard, unpacked builds.

| Drawing app | Tested versions |
| --- | --- |
| CLIP STUDIO PAINT | 5.2.1, 5.2.0, 5.1.5, 5.0.4 |
| UDM PAINT PRO (优动漫 PAINT PRO) | 4.0.5 |

Regional builds can share a version number but have different executables. Setup checks the SHA-256 hash of the selected `.exe`. Use **Check Compatibility** to confirm support for your copy.

1. **Save and back up your work**, then quit the drawing app completely.
2. Open the [latest release](https://github.com/FinderBGG/csp-tool-plus/releases/latest). Under **Assets**, download the file ending in `-Setup.exe`.
3. Run Setup, select the drawing app’s main `.exe` file, and click **Check Compatibility**. Setup blocks unsupported builds by default.
4. If the app is supported, click **Install**. Start the app within **15 minutes** and leave it open for at least **10 seconds** after it finishes loading so Setup can verify startup.
5. Open a copy of a project. Draw a few strokes, try Undo, then save, close, and reopen the copy. Check the result before working on the original.

## Update or uninstall

- **Update** — Updates are checked only when you request them. Use **CSP Tool PLUS → Check for Updates** to open the release page in your browser, or click **Update** in Setup to check and download a SHA-256-verified installer. Quit the drawing app, run the new installer, select the same executable, and click **Install** to upgrade in place.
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
- **Need the previous plug-in version?** While an upgrade is still awaiting verification, use the [trial rollback command](docs/DEVELOPMENT.md#installer-command-line). A normal uninstall restores the state before the first installation.

</details>

<details>
<summary>How do I change the language or open the brush panel?</summary>

Go to **CSP Tool PLUS → Tool Settings → Global Switches → Language**, choose System, 简体中文, or English, and click **OK** to save. The top-level menu name changes the next time the app starts. In Setup, you can also switch language at the bottom-left of **About**.

Hold `Ctrl + Alt` (enabled by default) or open **CSP Tool PLUS → Brush Quick HUD**. Customize or turn off the modifier shortcut and panel anchor on the **Brush Quick HUD** page in Tool Settings.

</details>

## Feedback and license

- [Report an issue](https://github.com/FinderBGG/csp-tool-plus/issues/new?template=bug_report.md) with the plug-in version, compatibility result, GPU details, and steps to reproduce. Check logs for personal names, paths, and project titles. Keep artwork, app executables, and unredacted logs private.
- Follow the [security policy](SECURITY.md) to report vulnerabilities privately. For build instructions, tests, and release history, see the [developer guide](docs/DEVELOPMENT.md) and [releases](https://github.com/FinderBGG/csp-tool-plus/releases).

CSP Tool PLUS is independent of the drawing app vendors. They do not sponsor or endorse it. The plug-in changes how parts of the app behave at runtime. This repository does not include the drawing apps.

The source and binaries are licensed under [PolyForm Noncommercial 1.0.0](LICENSE). The project claims no rights to your artwork. See the [copyright notice](NOTICE), [third-party licenses](THIRD_PARTY_NOTICES.md), and [asset provenance](PROVENANCE.md).

```text
Required Notice: Copyright 2026 xxluer (https://github.com/FinderBGG/csp-tool-plus)
```
