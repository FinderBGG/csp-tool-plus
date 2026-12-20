"""Automated 5-Gate Pre-Package Zero-Upstream Audit for CSP Tool PLUS.

Hardened for:
  - B04: Explicit exceptions everywhere (zero Python `assert` so `python -O` enforces all gates)
  - B05: Marked explicitly as pre-package audit stage; clears/writes failure report on errors
  - B06: Scans .inc/.asm/.def/.bat/.cmd/.ps1/.sh/.manifest/.gitattributes + extensionless root files
         with exact file:line diagnostics and documented allowlist rationales
  - S06: Exact test manifest / allowlist enforcement (refuses to run stray EXEs in out/core-base/tests)
  - B03: Compiles audit test binaries with /UNDEBUG so assertions stay active
  - R01: Enforces 22 frozen exports + runs loader_r01_s03_tests
"""
from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import os
import pathlib
import re
import subprocess
import sys

sys.stdout.reconfigure(encoding="utf-8")

BUILD_DIR = pathlib.Path(__file__).resolve().parent
REPO_ROOT = BUILD_DIR.parent

sys.path.insert(0, str(BUILD_DIR))
import common_build_config as cfg
import pefile

# Split-constructed forbidden tokens so this audit script itself stays 0-hit clean.
BANNED_SOURCE_TOKENS = (
    "MM" + "mmmoko",
    "Cat" + "Dui",
    "nim_" + "duilib",
    "CELSYS_" + "PleaseOptmizeTheBasicExperience_onegai",
    "Copyright (c) " + "CELSYS",
    "TriglavPlug" + "InSDK",
    "Sa" + "i2",
    "Paint" + "Tool",
    "Pro" + "create",
    "Kri" + "ta",
    "Photo" + "shop",
)

BANNED_PE_RESIDUALS = (
    ("Sk" + "Canvas").encode("ascii"),
    ("lib" + "png").encode("ascii"),
    ("lib" + "webp").encode("ascii"),
    ("Cx" + "Image").encode("ascii"),
    ("dui" + "lib").encode("ascii"),
    ("Dui" + "Resource").encode("ascii"),
    ("Json::" + "Value").encode("ascii"),
    ("MM" + "mmmoko").encode("ascii"),
    ("Cat" + "Dui").encode("ascii"),
    ("nim_" + "duilib").encode("ascii"),
    ("TriglavPlug" + "InSDK").encode("ascii"),
    ("CELSYS_" + "Please").encode("ascii"),
    ("CSP" + "MODVP.dll").encode("ascii"),
)

FORBIDDEN_FILENAMES = {
    "catdui.cpp", "catdui.h", "colwheelwnd.cpp", "colwheelwnd.h",
    "lchcolorcontrol.cpp", "lchcolorcontrol.h",
    "replacecolor.cpp", "replacecolor.h", "replacecolorform.cpp",
    "ta_hsv.cpp", "ta_colorbalance.cpp", "ta_tonecurve.cpp",
    "scriptaction_applyeffects.cpp", "layerobject.cpp",
    "addresstable.cpp", "addresstable.h", "cspmod.cpp", "cspmod.h",
    "csphelper.cpp", "csphelper.h", "cspdata.cpp", "cspdata.h",
    ("triglavplug" + "insdk.h"), "aaload.dll", "smoothfilter_replacecolor.dll",
    ("unified-" + "setup.ico"),
}

FORBIDDEN_DIR_NAMES = {"duiresource", "replacecolor", ("triglavplug" + "insdk")}

# B06: Every exempted file carries an explicit rationale (negative-check rule definitions only).
AUDIT_SCRIPT_ALLOWLIST_REASONS = {
    "build/common_build_config.py": "Defines forbidden include path substrings enforced at compile time",
    "build/audit_zero_upstream.py": "Defines split-constructed banned tokens & PE residual gate rules",
    "core/build_clean_core_base.py": "Defines core PE banned-substring assertions",
    "filters/build_clean_filters.py": "Defines clean filter PE banned-substring assertions",
    "installer/build_unified.py": "Defines installer payload & notice banned-reference assertions",
    "installer/Tests.cs": "Asserts embedded notices exclude retired legacy dependency names",
}

SOURCE_EXTS = {
    ".h", ".hpp", ".c", ".cpp", ".inl", ".inc", ".asm", ".hlsl", ".rc", ".def",
    ".cjs", ".js", ".py", ".cs", ".xml", ".json", ".txt", ".md", ".yml", ".yaml",
    ".bat", ".cmd", ".ps1", ".sh", ".manifest",
}
# B06: Match dotfiles & extensionless text files by exact basename (Path.suffix is "" for ".gitattributes" / ".gitignore").
EXACT_TEXT_FILENAMES = {
    "LICENSE", "NOTICE", "VERSION",
    ".gitattributes", ".gitignore", ".editorconfig", ".npmrc",
}
EXTENSIONLESS_TEXT_FILES = EXACT_TEXT_FILENAMES

FROZEN_CORE_EXPORTS = cfg.FROZEN_CORE_EXPORTS_22

EXPECTED_CORE_TESTS_BASELINE = frozenset({
    "core_api_tests.exe",
    "core_lifecycle_r01_tests.exe",
    "native_filter_pass_lifecycle_tests.exe",
    "native_wheel_surface_tests.exe",
    "worktime_settings_tests.exe",
    "cspplus_menu_flip_tests.exe",
    "color_preview_debounce_tests.exe",
    "host_profile_v2_tests.exe",
    "idle_gate_tests.exe",
    "duration_format_tests.exe",
    "layer_label_style_tests.exe",
    "canvas_flip_tests.exe",
    "history_optimize_tests.exe",
    "scrollbar_hide_tests.exe",
    "mix_palette_tests.exe",
    "blend_mode_preview_tests.exe",
    "brush_size_hud_tests.exe",
    "navigator_preview_tests.exe",
    "search_box_popup_tests.exe",
    "tonal_smooth_tests.exe",
    "runtime_status_tests.exe",
    "update_checker_tests.exe",
})

ABS_WIN_PATH_ASCII_RE = re.compile(rb"(?i)[a-z]:\\[A-Za-z0-9_.\-\\ /]{4,240}")
ABS_WIN_PATH_UTF16_RE = re.compile(rb"(?i)[a-z]\x00:\x00\\\x00(?:[ -~]\x00){4,240}")


def require(cond: bool, msg: str) -> None:
    if not cond:
        raise RuntimeError(msg)


def get_git_commit() -> str:
    try:
        r = subprocess.run(["git", "rev-parse", "HEAD"], cwd=str(REPO_ROOT), capture_output=True, text=True, timeout=10)
        if r.returncode == 0:
            return r.stdout.strip()
    except Exception:
        pass
    return "unknown"


def collect_release_dlls() -> dict[str, pathlib.Path]:
    core_dll = cfg.OUT_ROOT / "core" / "CSPPlusCore.dll"
    loader_dll = cfg.OUT_ROOT / "loader" / "AA_CSPPlusLoader.dll"
    brushlab_dll = cfg.OUT_ROOT / "brushlab" / "CSP_BrushLab.dll"
    filters_dir = cfg.OUT_ROOT / "filters" / "dlls"
    native_passes = filters_dir / "SmoothFilter_NativePasses.dll"

    dlls: dict[str, pathlib.Path] = {
        "CSPPlusCore.dll": core_dll,
        "PlugIn/PAINT/AA_CSPPlusLoader.dll": loader_dll,
        "PlugIn/PAINT/CSP_BrushLab.dll": brushlab_dll,
        "SmoothFilter_NativePasses.dll": native_passes,
    }
    smooth = sorted(
        p for p in filters_dir.glob("SmoothFilter_*.dll")
        if p.name != "SmoothFilter_NativePasses.dll"
    )
    require(len(smooth) == 31, f"Expected exactly 31 SmoothFilter_*.dll in {filters_dir}, found {len(smooth)}")
    for p in smooth:
        require(p.name.lower() != "smoothfilter_replacecolor.dll", "Retired ReplaceColor DLL must not exist!")
        dlls[f"PlugIn/PAINT/{p.name}"] = p

    for rel, path in dlls.items():
        require(path.is_file(), f"Missing release DLL [{rel}]: {path}")
    return dlls


def scan_source_tree(root: pathlib.Path = REPO_ROOT) -> dict:
    scanned = 0
    bad_paths: list[str] = []
    bad_hits: list[str] = []
    scanned_exts: dict[str, int] = {}

    for p in root.rglob("*"):
        rel = p.relative_to(root).as_posix()
        parts_lower = [part.lower() for part in p.relative_to(root).parts]
        if any(part in ("out", "obj", "__pycache__", ".git") or part.startswith("out-") for part in parts_lower):
            continue
        if p.is_dir():
            if p.name.lower() in FORBIDDEN_DIR_NAMES:
                bad_paths.append(rel)
            continue
        if p.name.lower() in FORBIDDEN_FILENAMES:
            bad_paths.append(rel)
        ext = p.suffix.lower()
        name_lower = p.name.lower()
        if ext not in SOURCE_EXTS and p.name not in EXACT_TEXT_FILENAMES and name_lower not in EXACT_TEXT_FILENAMES:
            continue
        if rel in AUDIT_SCRIPT_ALLOWLIST_REASONS:
            continue
        scanned += 1
        key = ext if ext else p.name
        scanned_exts[key] = scanned_exts.get(key, 0) + 1
        lines = p.read_text(encoding="utf-8", errors="ignore").splitlines()
        for lineno, line in enumerate(lines, start=1):
            low = line.lower()
            for tok in BANNED_SOURCE_TOKENS:
                if tok.lower() in low:
                    bad_hits.append(f"{rel}:{lineno} -> {tok}")

    return {
        "passed": (not bad_paths) and (not bad_hits),
        "files_scanned": scanned,
        "scanned_by_ext": dict(sorted(scanned_exts.items())),
        "allowlist_count": len(AUDIT_SCRIPT_ALLOWLIST_REASONS),
        "forbidden_paths": len(bad_paths),
        "forbidden_path_list": bad_paths,
        "banned_hits": len(bad_hits),
        "banned_hit_list": bad_hits[:50],
    }


def gate1_source_isolation(root: pathlib.Path = REPO_ROOT) -> dict:
    res = scan_source_tree(root)
    require(res["forbidden_paths"] == 0, f"Gate 1 FAILED: forbidden upstream paths/files found: {res['forbidden_path_list']}")
    require(
        res["banned_hits"] == 0,
        "Gate 1 FAILED: banned upstream/SDK strings found:\n  " + "\n  ".join(res["banned_hit_list"][:20]),
    )
    print(f"[GATE 1 PASS] Source isolation: scanned={res['files_scanned']} files | forbidden_paths=0 | banned_hits=0")
    return res


def gate2_and_3_and_4_pe_audit(dlls: dict[str, pathlib.Path]) -> dict:
    udm_msvcp_env = os.environ.get("CSPPLUS_UDM_MSVCP140", "")
    udm_msvcp_path = pathlib.Path(udm_msvcp_env) if udm_msvcp_env else None
    udm_msvcp_exports: set[str] | None = None
    if udm_msvcp_path and udm_msvcp_path.is_file():
        upe = pefile.PE(str(udm_msvcp_path))
        udm_msvcp_exports = {s.name.decode("ascii", errors="replace") for s in upe.DIRECTORY_ENTRY_EXPORT.symbols if s.name}
        upe.close()

    pe_summary: dict[str, dict] = {}
    errors: list[str] = []

    for rel, path in dlls.items():
        size = path.stat().st_size
        blob = path.read_bytes()
        pe = pefile.PE(data=blob)

        exports: set[str] = set()
        forwarders: list[str] = []
        exp_dir = getattr(pe, "DIRECTORY_ENTRY_EXPORT", None)
        if exp_dir:
            for s in exp_dir.symbols:
                name = s.name.decode("ascii", errors="replace") if s.name else ""
                if name:
                    exports.add(name)
                if s.forwarder:
                    forwarders.append(f"{name}->{s.forwarder.decode('ascii', errors='replace')}")

        imports: dict[str, set[str]] = {}
        for entry in getattr(pe, "DIRECTORY_ENTRY_IMPORT", []):
            dll_name = entry.dll.decode("ascii", errors="replace").lower()
            imports[dll_name] = {imp.name.decode("ascii", errors="replace") for imp in entry.imports if imp.name}
        pe.close()

        sdl_exps = [e for e in exports if e.startswith("SDL_")]
        if sdl_exps:
            errors.append(f"{rel}: SDL_* exports found ({len(sdl_exps)})")
        if forwarders:
            errors.append(f"{rel}: export forwarders found ({forwarders[:5]})")
        for forbidden_imp in ("cspmod.dll", "cspmodvp.dll", "sdl3.dll"):
            if forbidden_imp in imports:
                errors.append(f"{rel}: forbidden static import {forbidden_imp}")

        for pat in BANNED_PE_RESIDUALS:
            if pat in blob:
                errors.append(f"{rel}: banned ASCII residual {pat!r}")
            if pat.decode("ascii").encode("utf-16le") in blob:
                errors.append(f"{rel}: banned UTF-16LE residual {pat!r}")

        # S01: Reject any embedded local Windows absolute build paths (ASCII or UTF-16LE) across ALL 35 DLLs.
        ascii_paths = ABS_WIN_PATH_ASCII_RE.findall(blob)
        utf16_paths = ABS_WIN_PATH_UTF16_RE.findall(blob)
        if ascii_paths:
            basenames = [pathlib.PureWindowsPath(p.decode("ascii", errors="replace")).name for p in ascii_paths[:5]]
            errors.append(f"{rel}: S01 embedded ASCII absolute Windows path(s) ({len(ascii_paths)}): {basenames}")
        if utf16_paths:
            basenames = [pathlib.PureWindowsPath(p.decode("utf-16le", errors="replace")).name for p in utf16_paths[:5]]
            errors.append(f"{rel}: S01 embedded UTF-16LE absolute Windows path(s) ({len(utf16_paths)}): {basenames}")

        if rel == "CSPPlusCore.dll":
            if exports != FROZEN_CORE_EXPORTS:
                errors.append(
                    f"CSPPlusCore.dll export mismatch: missing={sorted(FROZEN_CORE_EXPORTS - exports)} "
                    f"extra={sorted(exports - FROZEN_CORE_EXPORTS)}"
                )
            if size >= 4 * 1024 * 1024:
                errors.append(f"CSPPlusCore.dll exceeds 4 MB budget: {size:,} B")
            k32 = imports.get("kernel32.dll", set())
            if "VirtualProtectEx" not in k32 or "OpenProcess" not in k32:
                errors.append("CSPPlusCore.dll missing VirtualProtectEx/OpenProcess")
        elif rel == "PlugIn/PAINT/AA_CSPPlusLoader.dll":
            if exports != {"TriglavPluginCall"}:
                errors.append(f"AA_CSPPlusLoader.dll exports mismatch: {sorted(exports)}")
            if size >= 64 * 1024:
                errors.append(f"AA_CSPPlusLoader.dll exceeds 64 KB budget: {size:,} B")
            if "csppluscore.dll" in imports or "msvcp140.dll" in imports:
                errors.append(f"AA_CSPPlusLoader.dll has forbidden static import: {sorted(imports)}")
        elif rel == "PlugIn/PAINT/CSP_BrushLab.dll":
            for req in ("TriglavPluginCall", "CSPBrushLab_OpenPanelV1"):
                if req not in exports:
                    errors.append(f"CSP_BrushLab.dll missing export {req}")
            if "csppluscore.dll" in imports:
                errors.append("CSP_BrushLab.dll must have 0 static imports of CSPPlusCore.dll")
            k32 = imports.get("kernel32.dll", set())
            if "VirtualProtectEx" not in k32 or "OpenProcess" not in k32:
                errors.append("CSP_BrushLab.dll missing VirtualProtectEx/OpenProcess")
            if "_Mtx_init_in_situ" not in imports.get("msvcp140.dll", set()):
                errors.append("CSP_BrushLab.dll missing _Mtx_init_in_situ (UDM CRT gate)")
        elif rel == "SmoothFilter_NativePasses.dll":
            if "NativePasses_Execute" not in exports:
                errors.append("SmoothFilter_NativePasses.dll missing NativePasses_Execute")
            if "csppluscore.dll" in imports:
                errors.append("SmoothFilter_NativePasses.dll must have 0 static imports of CSPPlusCore.dll")
        elif rel.startswith("PlugIn/PAINT/SmoothFilter_"):
            if "TriglavPluginCall" not in exports:
                errors.append(f"{rel} missing TriglavPluginCall")
            if "csppluscore.dll" in imports:
                errors.append(f"{rel} must have 0 static imports of CSPPlusCore.dll")

        msvcp = imports.get("msvcp140.dll", set())
        if "_Mtx_lock" in msvcp and "_Mtx_init_in_situ" not in msvcp:
            errors.append(f"{rel}: imports _Mtx_lock without _Mtx_init_in_situ (UDM CRT incompatible)")
        if udm_msvcp_exports is not None and msvcp:
            missing_udm = sorted(msvcp - udm_msvcp_exports)
            if missing_udm:
                errors.append(f"{rel}: imports symbols missing in UDM msvcp140.dll: {missing_udm}")

        pe_summary[rel] = {
            "bytes": size,
            "sha256": hashlib.sha256(blob).hexdigest(),
            "exports": len(exports),
            "forwarders": len(forwarders),
            "msvcp_mtx_init_in_situ": "_Mtx_init_in_situ" in msvcp,
        }

    require(not errors, "Gate 2/3/4 FAILED:\n  " + "\n  ".join(errors))

    core_sz = pe_summary["CSPPlusCore.dll"]["bytes"]
    loader_sz = pe_summary["PlugIn/PAINT/AA_CSPPlusLoader.dll"]["bytes"]
    print(f"[GATE 2 PASS] PE audit: {len(dlls)}/35 DLLs | 0 SDL_* | 0 forwarders | 0 legacy imports | 0 residual strings")
    print(
        f"[GATE 3 PASS] Size budget: CSPPlusCore.dll = {core_sz:,} B ({core_sz / (1024 * 1024):.2f} MB < 4.00 MB), "
        f"AA_CSPPlusLoader.dll = {loader_sz:,} B ({loader_sz / 1024:.1f} KB < 64.0 KB)"
    )
    print(
        f"[GATE 4 PASS] Compatibility: UDM CRT (_Mtx_init_in_situ + live msvcp140={'checked' if udm_msvcp_exports else 'optional-unset'}), "
        f"VirtualProtectEx+OpenProcess=YES, 0 core static imports in BrushLab/Loader/Filters"
    )
    return pe_summary


def live_dll_abi_smoke(core_dll: pathlib.Path, loader_dll: pathlib.Path) -> None:
    script = r"""
import ctypes, sys
def req(cond, msg):
    if not cond:
        raise RuntimeError(msg)
core_path, loader_path = sys.argv[1], sys.argv[2]
k32 = ctypes.WinDLL("kernel32", use_last_error=True)
k32.LoadLibraryExW.argtypes = [ctypes.c_wchar_p, ctypes.c_void_p, ctypes.c_uint32]
k32.LoadLibraryExW.restype = ctypes.c_void_p
h_core = k32.LoadLibraryExW(core_path, None, 0x00000008)
req(bool(h_core), f"LoadLibraryExW(CSPPlusCore.dll) failed: {ctypes.get_last_error()}")
core = ctypes.CDLL(core_path, handle=h_core)

core.CSPPlus_GetActiveColorMixPaintMode.restype = ctypes.c_uint32
req(core.CSPPlus_GetActiveColorMixPaintMode() == 0, "ColorMixPaintMode != 0")

core.CSPPlus_GetBrushBridgeV1.argtypes = [ctypes.c_void_p]
core.CSPPlus_GetBrushBridgeV1.restype = ctypes.c_bool
req(core.CSPPlus_GetBrushBridgeV1(None) is False, "GetBrushBridgeV1(None) != False")

core.CSPPlus_IsFilterPreviewEnabled.restype = ctypes.c_bool
_ = core.CSPPlus_IsFilterPreviewEnabled()

core.CSPPlus_Initialize.restype = ctypes.c_bool
init_ok = core.CSPPlus_Initialize()
req(init_ok is False, f"Unknown python.exe host should fail CSPPlus_Initialize cleanly, got {init_ok}")

core.CSPPlus_CommitInitializationV2.argtypes = [ctypes.c_void_p]
core.CSPPlus_CommitInitializationV2.restype = ctypes.c_bool
req(core.CSPPlus_CommitInitializationV2(None) is False, "CommitInitializationV2 must fail when not prepared")

core.CSPPlus_GetInitStatusV1.argtypes = [ctypes.c_void_p]
core.CSPPlus_GetInitStatusV1.restype = ctypes.c_bool
req(core.CSPPlus_GetInitStatusV1(None) is False, "GetInitStatusV1(None) must fail")

core.CSPPlus_AbortInitialization()

h_loader = k32.LoadLibraryExW(loader_path, None, 0x00000008)
req(bool(h_loader), f"LoadLibraryExW(AA_CSPPlusLoader.dll) failed: {ctypes.get_last_error()}")
print("LIVE_ABI_SMOKE_PASS")
"""
    r = subprocess.run([sys.executable, "-c", script, str(core_dll), str(loader_dll)], capture_output=True, text=True, timeout=30)
    require(r.returncode == 0 and "LIVE_ABI_SMOKE_PASS" in r.stdout, f"Live ABI smoke failed:\n{r.stdout}\n{r.stderr}")


def run_test_exe(
    exe: pathlib.Path,
    args: list[str] | None = None,
    cwd: pathlib.Path | None = None,
    extra_path_dirs: list[pathlib.Path] | None = None,
) -> str:
    cmd = [str(exe)] + (args or [])
    env = os.environ.copy()
    if extra_path_dirs:
        prefix = os.pathsep.join(str(d) for d in extra_path_dirs)
        env["PATH"] = prefix + os.pathsep + env.get("PATH", "")
    r = subprocess.run(
        cmd,
        cwd=str(cwd or exe.parent),
        env=env,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=180,
    )
    if r.returncode != 0:
        raise RuntimeError(f"Test FAILED ({exe.name}, rc={r.returncode}):\n{r.stdout}\n{r.stderr}")
    return (r.stdout.strip().splitlines() or ["PASS"])[-1]


def build_and_run_abi_and_module_tests() -> list[dict]:
    out_dir = cfg.OUT_ROOT / "audit-tests"
    out_dir.mkdir(parents=True, exist_ok=True)
    vcvars = cfg.find_vcvars64()

    abi_obj = out_dir / "abi"
    loc_obj = out_dir / "loc"
    okl_obj = out_dir / "okl"
    ton_obj = out_dir / "ton"
    for d in (abi_obj, loc_obj, okl_obj, ton_obj):
        d.mkdir(parents=True, exist_ok=True)

    adj_dir = REPO_ROOT / "modules" / "custom_adj"
    tonal_dir = REPO_ROOT / "modules" / "tonal_hooks"
    inc_abi = " ".join(cfg.assert_clean_include_dirs([cfg.INCLUDE_DIR]))
    inc_adj = " ".join(cfg.assert_clean_include_dirs([cfg.INCLUDE_DIR, adj_dir]))
    inc_tonal = " ".join(cfg.assert_clean_include_dirs([cfg.INCLUDE_DIR, tonal_dir]))
    # B03: Never pass /DNDEBUG when compiling unit test binaries!
    base_flags = (
        "/nologo /utf-8 /std:c++20 /fp:strict /O2 /MD /EHsc /W3 /permissive- "
        "/UNDEBUG /DUNICODE /D_UNICODE /D_WINDOWS /DWIN32_LEAN_AND_MEAN /DNOMINMAX "
        "/D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR=1"
    )

    abi_exe = out_dir / "triglav_abi_layout_tests.exe"
    loc_exe = out_dir / "custom_adj_locator_tests.exe"
    oklab_exe = out_dir / "oklab_native_dialog_tests.exe"
    tonal_exe = out_dir / "tonal_hooks_tests.exe"

    cmds = [
        "@echo off",
        f'call "{vcvars}" >nul',
        f'cl {base_flags} /W4 /WX {inc_abi} "{REPO_ROOT / "tests" / "triglav_abi_layout_tests.cpp"}" '
        f'/Fo"{abi_obj}\\\\" /Fe:"{abi_exe}" /link /INCREMENTAL:NO',
        "if errorlevel 1 exit /b 1",
        f'cl {base_flags} {inc_adj} "{adj_dir / "tests" / "custom_adj_locator_tests.cpp"}" '
        f'"{adj_dir / "CustomAdjustmentLayerLocator.cpp"}" "{adj_dir / "tests" / "mock_cspplus_core.cpp"}" '
        f'/Fo"{loc_obj}\\\\" /Fe:"{loc_exe}" /link /INCREMENTAL:NO user32.lib gdi32.lib',
        "if errorlevel 1 exit /b 1",
        f'cl {base_flags} {inc_adj} "{adj_dir / "tests" / "oklab_native_dialog_tests.cpp"}" '
        f'"{adj_dir / "OklabAdjustments.cpp"}" "{adj_dir / "CustomAdjustmentLayer.cpp"}" '
        f'"{adj_dir / "CustomAdjustmentLayerLocator.cpp"}" "{adj_dir / "NativeCanvasCoordinates.cpp"}" '
        f'"{adj_dir / "tests" / "mock_cspplus_core.cpp"}" '
        f'/Fo"{okl_obj}\\\\" /Fe:"{oklab_exe}" /link /INCREMENTAL:NO user32.lib gdi32.lib d2d1.lib dwmapi.lib uxtheme.lib comctl32.lib',
        "if errorlevel 1 exit /b 1",
        f'cl {base_flags} {inc_tonal} "{tonal_dir / "tests" / "tonal_hooks_tests.cpp"}" '
        f'"{tonal_dir / "TonalHsvHook.cpp"}" "{tonal_dir / "TonalColorBalanceHook.cpp"}" '
        f'"{tonal_dir / "TonalToneCurveHook.cpp"}" "{tonal_dir / "TonalHooksModule.cpp"}" '
        f'/Fo"{ton_obj}\\\\" /Fe:"{tonal_exe}" /link /INCREMENTAL:NO user32.lib',
        "if errorlevel 1 exit /b 1",
    ]
    bat = out_dir / "build_audit_tests.cmd"
    bat.write_text("\n".join(cmds) + "\n", encoding="utf-8")
    r = subprocess.run(["cmd", "/d", "/c", str(bat)], cwd=str(out_dir), capture_output=True)
    if r.returncode != 0:
        raise RuntimeError(f"ABI/Module tests compile failed:\n{(r.stdout + r.stderr).decode('utf-8', errors='replace')}")

    return [
        {"name": "abi/triglav_abi_layout_tests.exe", "status": "PASS", "summary": run_test_exe(abi_exe)},
        {"name": "modules/custom_adj_locator_tests.exe", "status": "PASS", "summary": run_test_exe(loc_exe)},
        {"name": "modules/oklab_native_dialog_tests.exe", "status": "PASS", "summary": run_test_exe(oklab_exe)},
        {"name": "modules/tonal_hooks_tests.exe", "status": "PASS", "summary": run_test_exe(tonal_exe)},
    ]


def resolve_verified_core_tests(core_tests_dir: pathlib.Path) -> list[pathlib.Path]:
    """S06: Strictly require a complete, hash-verified test_manifest.json with unique names and >= 21 baseline tests."""
    require(core_tests_dir.is_dir(), f"Missing core tests directory: {core_tests_dir}")
    actual_exes = {p.name: p for p in core_tests_dir.glob("*.exe")}

    manifest_path = core_tests_dir.parent / "test_manifest.json"
    require(
        manifest_path.is_file(),
        f"S06 Gate FAILED: mandatory core test_manifest.json is missing ({manifest_path}); refusing legacy fallback",
    )
    doc = json.loads(manifest_path.read_text(encoding="utf-8"))
    entries = doc.get("tests") if isinstance(doc, dict) else None
    require(
        isinstance(entries, list) and len(entries) >= len(EXPECTED_CORE_TESTS_BASELINE),
        f"S06 Gate FAILED: invalid or incomplete test_manifest.json ({manifest_path})",
    )

    expected_names: set[str] = set()
    expected_hashes: dict[str, str] = {}
    for item in entries:
        require(isinstance(item, dict), f"S06 Gate FAILED: test_manifest.json entry must be an object with name+sha256: {item!r}")
        name = item.get("name")
        sha = item.get("sha256")
        require(
            isinstance(name, str) and name.endswith(".exe") and "/" not in name and "\\" not in name,
            f"S06 Gate FAILED: malformed test name in manifest: {name!r}",
        )
        require(
            name not in expected_names,
            f"S06 Gate FAILED: duplicate test entry in manifest: {name}",
        )
        require(
            isinstance(sha, str) and len(sha) == 64 and all(c in "0123456789abcdefABCDEF" for c in sha),
            f"S06 Gate FAILED: missing or invalid 64-hex sha256 for {name} in {manifest_path}",
        )
        expected_names.add(name)
        expected_hashes[name] = sha.lower()

    missing_baseline = sorted(EXPECTED_CORE_TESTS_BASELINE - expected_names)
    require(not missing_baseline, f"S06 Gate FAILED: test_manifest.json omitted baseline core tests: {missing_baseline}")

    stray = sorted(set(actual_exes.keys()) - expected_names)
    missing = sorted(expected_names - set(actual_exes.keys()))
    require(not stray, f"S06 Gate FAILED: unexpected stray EXE(s) in {core_tests_dir}: {stray}")
    require(not missing, f"S06 Gate FAILED: missing expected core test EXE(s) in {core_tests_dir}: {missing}")

    ordered: list[pathlib.Path] = []
    for name in sorted(expected_names):
        exe_path = actual_exes[name]
        actual_sha = hashlib.sha256(exe_path.read_bytes()).hexdigest().lower()
        require(
            actual_sha == expected_hashes[name],
            f"S06 Gate FAILED: core test SHA-256 mismatch for {name}: actual={actual_sha} expected={expected_hashes[name]}",
        )
        ordered.append(exe_path)
    return ordered


def gate5_regressions(dlls: dict[str, pathlib.Path], run_gpu_tests: bool = True) -> dict:
    results: list[dict] = []

    icon_gen = REPO_ROOT / "assets" / "color_mix_icons" / "generate_color_mix_icons.py"
    require(icon_gen.is_file(), f"Missing ColorMix icon generator: {icon_gen}")
    icon_chk = subprocess.run([sys.executable, "-O", str(icon_gen), "--verify"], capture_output=True, text=True, encoding="utf-8", errors="replace")
    require(icon_chk.returncode == 0, f"ColorMixIcons master verification failed:\n{icon_chk.stdout}\n{icon_chk.stderr}")
    results.append({"name": "assets/color_mix_icons_verify", "status": "PASS", "summary": icon_chk.stdout.strip().splitlines()[-1]})

    feed_gen = REPO_ROOT / "build" / "generate_update_manifest.py"
    require(feed_gen.is_file(), f"Missing update manifest generator: {feed_gen}")
    feed_chk = subprocess.run([sys.executable, "-O", str(feed_gen), "--self-test"], capture_output=True, text=True, encoding="utf-8", errors="replace")
    require(feed_chk.returncode == 0, f"Update manifest generator self-test failed:\n{feed_chk.stdout}\n{feed_chk.stderr}")
    results.append({"name": "build/generate_update_manifest_self_test", "status": "PASS", "summary": feed_chk.stdout.strip().splitlines()[-1]})

    live_dll_abi_smoke(dlls["CSPPlusCore.dll"], dlls["PlugIn/PAINT/AA_CSPPlusLoader.dll"])
    results.append({"name": "live_assembled_core_abi_smoke", "status": "PASS"})

    loader_obj = cfg.OUT_ROOT / "loader" / "obj"
    loader_smoke = loader_obj / "loader_smoke_tests.exe"
    mock_core = loader_obj / "CSPPlusCore.dll"
    require(loader_smoke.is_file() and mock_core.is_file(), f"Missing {loader_smoke} or {mock_core}")
    results.append({
        "name": "loader/loader_smoke_tests.exe",
        "status": "PASS",
        "summary": run_test_exe(loader_smoke, [str(dlls["PlugIn/PAINT/AA_CSPPlusLoader.dll"]), str(mock_core)]),
    })

    r01_exe = loader_obj / "loader_r01_s03_tests.exe"
    wrong_core = loader_obj / "wrong_dir" / "CSPPlusCore.dll"
    missing_dir = loader_obj / "missing_exports"
    missing_exe = missing_dir / "loader_r01_s03_tests.exe"
    missing_core = missing_dir / "CSPPlusCore.dll"
    require(r01_exe.is_file() and wrong_core.is_file() and missing_exe.is_file() and missing_core.is_file(),
            f"Missing R01/S03 loader test binaries under {loader_obj}")
    results.append({
        "name": "loader/loader_r01_s03_tests.exe(--main)",
        "status": "PASS",
        "summary": run_test_exe(r01_exe, ["--main", str(dlls["PlugIn/PAINT/AA_CSPPlusLoader.dll"]), str(mock_core), str(wrong_core)]),
    })
    results.append({
        "name": "loader/loader_r01_s03_tests.exe(--missing-exports)",
        "status": "PASS",
        "summary": run_test_exe(missing_exe, ["--missing-exports", str(dlls["PlugIn/PAINT/AA_CSPPlusLoader.dll"]), str(missing_core)]),
    })

    results.extend(build_and_run_abi_and_module_tests())

    core_tests_dir = cfg.OUT_ROOT / "core-base" / "tests"
    core_args_map = {
        "core_api_tests.exe": [str(core_tests_dir / "audit-core-api.ini")],
        "worktime_settings_tests.exe": [str(core_tests_dir / "audit-wt-settings.ini")],
        "host_profile_v2_tests.exe": [str(core_tests_dir / "audit-profile-v2")],
        "runtime_status_tests.exe": [str(core_tests_dir / "audit-runtime-status")],
    }
    core_exes = resolve_verified_core_tests(core_tests_dir)
    for exe in core_exes:
        if exe.name == "worktime_settings_tests.exe":
            ini = core_tests_dir / "audit-wt-settings.ini"
            if ini.exists():
                ini.unlink()
        results.append({"name": f"core/{exe.name}", "status": "PASS", "summary": run_test_exe(exe, core_args_map.get(exe.name))})

    filter_exes = [
        cfg.OUT_ROOT / "filters" / "obj" / "extended" / "tests_gauss_motion_gpu.exe",
        cfg.OUT_ROOT / "filters" / "obj" / "lens" / "lens_tests.exe",
        cfg.OUT_ROOT / "filters" / "obj" / "radial" / "radial_tests.exe",
        cfg.OUT_ROOT / "filters" / "obj" / "rotation" / "rotation_tests.exe",
        cfg.OUT_ROOT / "filters" / "obj" / "native_passes" / "native_passes_tests.exe",
    ]
    if run_gpu_tests:
        filters_dll_dir = cfg.OUT_ROOT / "filters" / "dlls"
        for exe in filter_exes:
            require(exe.is_file(), f"Missing filter test: {exe}")
            results.append({
                "name": f"filters/{exe.name}",
                "status": "PASS",
                "summary": run_test_exe(exe, extra_path_dirs=[filters_dll_dir]),
            })
        sys32 = pathlib.Path(os.environ.get("SystemRoot", r"C:\Windows")) / "System32"
        if (sys32 / "d3d11_3SDKLayers.dll").is_file() or (sys32 / "d3d11sdklayers.dll").is_file():
            np_exe = cfg.OUT_ROOT / "filters" / "obj" / "native_passes" / "native_passes_tests.exe"
            env_dbg = os.environ.copy()
            env_dbg["PATH"] = str(filters_dll_dir) + os.pathsep + env_dbg.get("PATH", "")
            env_dbg["CSPPLUS_D3D11_DEBUG"] = "1"
            env_dbg["CSPPLUS_D3D11_DEBUG_REQUIRED"] = "1"
            r_dbg = subprocess.run([str(np_exe)], cwd=str(np_exe.parent), env=env_dbg, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=180)
            require(r_dbg.returncode == 0, f"R09 D3D11 Debug Layer test failed (rc={r_dbg.returncode}):\n{r_dbg.stdout}\n{r_dbg.stderr}")
            r09_lines = [ln.strip() for ln in r_dbg.stdout.splitlines() if "[R09/P04]" in ln]
            require(bool(r09_lines) and "debugLayer=1" in r09_lines[-1], f"R09 Debug Layer expected debugLayer=1, got: {r_dbg.stdout}")
            results.append({
                "name": "filters/native_passes_tests.exe(R09_debug_layer)",
                "status": "PASS",
                "summary": r09_lines[-1],
            })
        gpu_status = "PASS"
    else:
        for exe in filter_exes:
            results.append({"name": f"filters/{exe.name}", "status": "SKIPPED", "summary": "--skip-gpu-tests"})
        gpu_status = "SKIPPED"

    passed_count = sum(1 for r in results if r["status"] == "PASS")
    skipped_count = sum(1 for r in results if r["status"] == "SKIPPED")
    print(
        f"[GATE 5 PASS] Pre-package regressions: {passed_count} PASS, {skipped_count} SKIPPED "
        f"(gpu_tests={gpu_status}; installer tests run separately in Step 7)"
    )
    return {
        "passed": True,
        "count_passed": passed_count,
        "count_skipped": skipped_count,
        "gpu_tests_status": gpu_status,
        "suites": results,
    }


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--skip-gpu-tests", action="store_true")
    parser.add_argument("--report", type=pathlib.Path, default=cfg.OUT_ROOT / "zero_upstream_audit_report.json")
    args = parser.parse_args()

    # B05: Never leave a stale passing report from an earlier run if this audit fails.
    args.report.parent.mkdir(parents=True, exist_ok=True)
    report: dict = {
        "stage": "pre_package_zero_upstream_audit",
        "covers_installer_packaging": False,
        "passed": False,
        "created_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "git_commit": get_git_commit(),
        "python_optimize_flag": sys.flags.optimize,
        "gpu_tests_requested": not args.skip_gpu_tests,
    }
    args.report.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    try:
        dlls = collect_release_dlls()
        g1 = gate1_source_isolation()
        g234 = gate2_and_3_and_4_pe_audit(dlls)
        g5 = gate5_regressions(dlls, run_gpu_tests=not args.skip_gpu_tests)
        report.update({
            "passed": True,
            "gates_passed": "5/5",
            "gpu_tests_status": g5["gpu_tests_status"],
            "gate1_source_isolation": g1,
            "gate2_3_4_pe_audit": g234,
            "gate5_regressions": g5,
        })
    except Exception as exc:
        report["passed"] = False
        report["error"] = str(exc)
        args.report.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
        raise

    args.report.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"\n[ALL 5 PRE-PACKAGE GATES PASSED] Report: {args.report} (Note: installer build & tests run in Step 7)")


if __name__ == "__main__":
    main()
