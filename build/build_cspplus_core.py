"""Assemble unified CSPPlusCore.dll from in-repo core/, ui/, modules/, include/, and third_party/minhook/.

Hardened for B04 (no Python assert), B08 (single version source), and R01 (22 frozen C exports).
"""
from __future__ import annotations

import argparse
import hashlib
import pathlib
import subprocess
import sys

sys.stdout.reconfigure(encoding="utf-8")

BUILD_DIR = pathlib.Path(__file__).resolve().parent
REPO_ROOT = BUILD_DIR.parent
INCLUDE_DIR = REPO_ROOT / "include"
CORE_DIR = REPO_ROOT / "core"
UI_DIR = REPO_ROOT / "ui"
VHSV_DIR = CORE_DIR / "vhsv"
FILTERS_NP_DIR = REPO_ROOT / "filters" / "SmoothFilter_NativePasses"
MOD_DIR = REPO_ROOT / "modules"
MINHOOK_DIR = REPO_ROOT / "third_party" / "minhook"

sys.path.insert(0, str(BUILD_DIR))
import common_build_config as cfg
import pefile

OUT_DIR = cfg.OUT_ROOT / "core"
OBJ_DIR = OUT_DIR / "obj"
DLL_OUT = OUT_DIR / "CSPPlusCore.dll"

FROZEN_EXPORTS = cfg.FROZEN_CORE_EXPORTS_22

MINHOOK_C = [
    MINHOOK_DIR / "src" / "buffer.c",
    MINHOOK_DIR / "src" / "hook.c",
    MINHOOK_DIR / "src" / "trampoline.c",
    MINHOOK_DIR / "src" / "hde" / "hde32.c",
    MINHOOK_DIR / "src" / "hde" / "hde64.c",
]

CORE_UI_CPP = [
    CORE_DIR / "CspVirtualProtect.cpp",
    CORE_DIR / "CspPlusHooks.cpp",
    CORE_DIR / "CspPlusAddresses.cpp",
    CORE_DIR / "CspPlusHost.cpp",
    CORE_DIR / "CspPlusStrings.cpp",
    CORE_DIR / "CspPlusModules.cpp",
    CORE_DIR / "HostProfileSession.cpp",
    UI_DIR / "NativeMessageBox.cpp",
    UI_DIR / "NativeAboutDialog.cpp",
    UI_DIR / "NativeCanvasCoordinates.cpp",
    CORE_DIR / "CspPlusCoreMain.cpp",
    CORE_DIR / "CSPIdleGate.cpp",
    CORE_DIR / "WorkTimeDisplay.cpp",
    CORE_DIR / "LayerLabelSettings.cpp",
    CORE_DIR / "LayerLabelDisplay.cpp",
    CORE_DIR / "CanvasFlipOptimize.cpp",
    CORE_DIR / "HistoryOptimize.cpp",
    CORE_DIR / "ScrollbarHideOptimize.cpp",
    CORE_DIR / "MixPaletteOptimize.cpp",
    CORE_DIR / "BlendModePreviewModule.cpp",
    CORE_DIR / "BrushSizeHudModule.cpp",
    CORE_DIR / "NavigatorPreviewModule.cpp",
    CORE_DIR / "SearchBoxPopupModule.cpp",
    CORE_DIR / "ColorPreviewDebounce.cpp",
    CORE_DIR / "NativeFilterPassModule.cpp",
    CORE_DIR / "TonalSmoothModule.cpp",
    CORE_DIR / "UpdateChecker.cpp",
    CORE_DIR / "VhsvModule.cpp",
    VHSV_DIR / "color" / "vhsv.cpp",
    VHSV_DIR / "bridge" / "csp_snapshot.cpp",
    VHSV_DIR / "bridge" / "csp_hsv.cpp",
    UI_DIR / "WorkTimeSettings.cpp",
    UI_DIR / "CspPlusMenu.cpp",
]

COLOR_MIX_CPP = [
    MOD_DIR / "color_mix" / "ColorMixModule.cpp",
]

FEATURE_A_CPP = [
    MOD_DIR / "brush_bridge" / "BrushGpuBatch.cpp",
    MOD_DIR / "brush_bridge" / "BrushGpuShadow.cpp",
    MOD_DIR / "brush_bridge" / "BrushPerformance.cpp",
    MOD_DIR / "brush_bridge" / "BrushRouteDiagnostics.cpp",
    MOD_DIR / "brush_bridge" / "CspModBrushBridge.cpp",
    MOD_DIR / "transform" / "FreeTransform.cpp",
    MOD_DIR / "transform" / "FreeTransformLocator.cpp",
    MOD_DIR / "transform" / "TransformFramePump.cpp",
    MOD_DIR / "transform" / "TransformPreview.cpp",
    MOD_DIR / "transform" / "TransformVisualNative.cpp",
    MOD_DIR / "transform" / "TransformVisualPreview.cpp",
    MOD_DIR / "color_preview" / "DelayColorPreview.cpp",
    MOD_DIR / "color_preview" / "ExtraColorPreview.cpp",
    MOD_DIR / "color_preview" / "LayerCanvasPreview.cpp",
    MOD_DIR / "timelapse" / "TimeLapseExport.cpp",
    MOD_DIR / "effects_batch" / "ApplyEffectsBatch.cpp",
    MOD_DIR / "effects_batch" / "EffectsHistory.cpp",
    MOD_DIR / "effects_batch" / "LayerTreeTraverser.cpp",
]

CUSTOM_ADJ_CPP = [
    MOD_DIR / "custom_adj" / "CustomAdjustmentLayer.cpp",
    MOD_DIR / "custom_adj" / "CustomAdjustmentLayerLocator.cpp",
    MOD_DIR / "custom_adj" / "NativeCanvasCoordinates.cpp",
    MOD_DIR / "custom_adj" / "OklabAdjustments.cpp",
]

TONAL_CPP = [
    MOD_DIR / "tonal_hooks" / "TonalColorBalanceHook.cpp",
    MOD_DIR / "tonal_hooks" / "TonalHooksModule.cpp",
    MOD_DIR / "tonal_hooks" / "TonalHsvHook.cpp",
    MOD_DIR / "tonal_hooks" / "TonalToneCurveHook.cpp",
]

BOOTSTRAP_CPP = [
    BUILD_DIR / "CspPlusAssemblyBootstrap.cpp",
]


def require(cond: bool, msg: str) -> None:
    if not cond:
        raise RuntimeError(msg)


def run_batch(cmd_path: pathlib.Path, lines: list[str], cwd: pathlib.Path) -> None:
    cmd_path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    proc = subprocess.run(
        ["cmd", "/d", "/c", str(cmd_path)],
        cwd=cwd,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )
    out = proc.stdout.decode("utf-8", errors="replace")
    print(out)
    if proc.returncode != 0:
        raise SystemExit(proc.returncode)


def compile_group(
    cmds: list[str],
    prefix: str,
    sources: list[pathlib.Path],
    inc_dirs: list[pathlib.Path],
    ver_flag: str,
    is_c: bool = False,
) -> list[pathlib.Path]:
    inc_flags = " ".join(cfg.assert_clean_include_dirs(inc_dirs))
    group_obj_dir = OBJ_DIR / prefix
    group_obj_dir.mkdir(parents=True, exist_ok=True)
    if is_c:
        flags = (
            "/nologo /utf-8 /MP /O2 /MD /W3 /DNDEBUG /DUNICODE /D_UNICODE /D_WINDOWS "
            f"/DWIN32_LEAN_AND_MEAN /D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR=1 {ver_flag} {inc_flags}"
        )
    else:
        flags = (
            "/nologo /utf-8 /MP /std:c++20 /fp:strict /O2 /MD /EHsc /W3 /permissive- "
            "/DNDEBUG /DUNICODE /D_UNICODE /D_WINDOWS /DWIN32_LEAN_AND_MEAN /DNOMINMAX "
            f"/D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR=1 /DCSPPLUS_CORE_EXPORTS {ver_flag} {inc_flags}"
        )
    objs: list[pathlib.Path] = []
    src_args: list[str] = []
    for src in sources:
        require(src.exists(), f"Missing source file: {src}")
        objs.append(group_obj_dir / f"{src.stem}.obj")
        src_args.append(f'"{src}"')
    cmds += [
        f'cl {flags} /c /Fo"{group_obj_dir}\\\\" ' + " ".join(src_args),
        "if errorlevel 1 exit /b 1",
    ]
    return objs


def build(version: str) -> pathlib.Path:
    ver_flag = cfg.product_version_define_flag(version)
    OBJ_DIR.mkdir(parents=True, exist_ok=True)
    cmds = ["@echo off", f'call "{cfg.find_vcvars64()}" >nul']
    all_objs: list[pathlib.Path] = []

    all_objs += compile_group(cmds, "mh", MINHOOK_C, [MINHOOK_DIR / "include"], ver_flag, is_c=True)
    all_objs += compile_group(
        cmds,
        "core_ui",
        CORE_UI_CPP,
        [INCLUDE_DIR, CORE_DIR, UI_DIR, VHSV_DIR, FILTERS_NP_DIR, MINHOOK_DIR / "include"],
        ver_flag,
    )
    all_objs += compile_group(
        cmds,
        "colorMix",
        COLOR_MIX_CPP,
        [INCLUDE_DIR, CORE_DIR, UI_DIR, VHSV_DIR, MINHOOK_DIR / "include", MOD_DIR / "color_mix"],
        ver_flag,
    )
    all_objs += compile_group(
        cmds,
        "feat_a",
        FEATURE_A_CPP,
        [
            INCLUDE_DIR,
            MOD_DIR / "brush_bridge",
            MOD_DIR / "transform",
            MOD_DIR / "color_preview",
            MOD_DIR / "timelapse",
            MOD_DIR / "effects_batch",
        ],
        ver_flag,
    )
    all_objs += compile_group(cmds, "custom_adj", CUSTOM_ADJ_CPP, [INCLUDE_DIR, MOD_DIR / "custom_adj"], ver_flag)
    all_objs += compile_group(cmds, "tonal", TONAL_CPP, [INCLUDE_DIR, MOD_DIR / "tonal_hooks"], ver_flag)
    all_objs += compile_group(cmds, "boot", BOOTSTRAP_CPP, [INCLUDE_DIR], ver_flag)

    rsp = OBJ_DIR / "link_objs.rsp"
    rsp.write_text("\n".join(f'"{p}"' for p in all_objs) + "\n", encoding="utf-8")

    libs = (
        "user32.lib gdi32.lib advapi32.lib ole32.lib windowscodecs.lib "
        "uxtheme.lib dwmapi.lib comctl32.lib shell32.lib winmm.lib "
        "d3d11.lib d3dcompiler.lib d2d1.lib dxgi.lib"
    )
    cmds += [
        f'link /nologo /DLL /INCREMENTAL:NO /OPT:REF /OPT:ICF /OUT:"{DLL_OUT}" @"{rsp}" {libs}',
        "if errorlevel 1 exit /b 1",
    ]
    run_batch(OBJ_DIR / "build_full_core.cmd", cmds, OUT_DIR)
    return DLL_OUT


def quick_verify(dll_path: pathlib.Path, version: str) -> None:
    size = dll_path.stat().st_size
    require(size < 4 * 1024 * 1024, f"CSPPlusCore.dll exceeds 4 MB budget: {size:,} B")

    pe = pefile.PE(str(dll_path))
    exports = {e.name.decode("ascii", errors="replace") for e in pe.DIRECTORY_ENTRY_EXPORT.symbols if e.name}
    forwarders = [
        (e.name.decode("ascii", errors="replace"), e.forwarder.decode("ascii", errors="replace"))
        for e in pe.DIRECTORY_ENTRY_EXPORT.symbols
        if e.forwarder
    ]
    require(not forwarders, f"Forbidden export forwarders: {forwarders[:10]}")
    require(
        exports == FROZEN_EXPORTS,
        f"Export mismatch! missing={sorted(FROZEN_EXPORTS - exports)} extra={sorted(exports - FROZEN_EXPORTS)}",
    )

    imports_by_dll: dict[str, set[str]] = {}
    for entry in pe.DIRECTORY_ENTRY_IMPORT:
        dll = entry.dll.decode("ascii", errors="replace").lower()
        imports_by_dll[dll] = {imp.name.decode("ascii", errors="replace") for imp in entry.imports if imp.name}
    pe.close()

    for bad in ("cspmod.dll", "cspmodvp.dll", "sdl3.dll"):
        require(bad not in imports_by_dll, f"Forbidden static import: {bad}")

    k32 = imports_by_dll.get("kernel32.dll", set())
    require("VirtualProtectEx" in k32 and "OpenProcess" in k32, "Missing VirtualProtectEx/OpenProcess")

    msvcp = imports_by_dll.get("msvcp140.dll", set())
    if "_Mtx_lock" in msvcp:
        require("_Mtx_init_in_situ" in msvcp, "Missing _Mtx_init_in_situ (UDM CRT gate)")

    sha256 = hashlib.sha256(dll_path.read_bytes()).hexdigest()
    print(
        f"[FULL CORE ASSEMBLY OK] {dll_path} | version={version} | {size:,} B ({size / (1024 * 1024):.2f} MB) | "
        f"exports={len(exports)}/{len(FROZEN_EXPORTS)} exact | forwarders=0 | VirtualProtectEx+OpenProcess=YES | "
        f"_Mtx_init_in_situ={'YES' if '_Mtx_init_in_situ' in msvcp else 'N/A'} | sha256={sha256}"
    )


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--version", default=None, help="Product version tag (defaults to repo VERSION)")
    args = ap.parse_args()
    version = cfg.read_repo_version() if args.version is None else args.version.strip()
    cfg.validate_version_tag(version)
    dll = build(version)
    quick_verify(dll, version)


if __name__ == "__main__":
    main()
