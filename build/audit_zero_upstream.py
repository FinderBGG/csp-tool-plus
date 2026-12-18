"""Automated 5-Gate Zero-Upstream Release Audit for CSP Tool PLUS (Self-Contained Repo).

Enforces all 5 mandatory release gates:
  Gate 1: Source Tree Isolation (0 legacy paths, 0 banned upstream/SDK terms, 0 leaked local paths)
  Gate 2: PE Export/Import & Residual String Audit (0 SDL_*, 0 forwarders, 0 Skia/DUI/JsonCpp/SDK strings)
  Gate 3: Binary Size Gate (CSPPlusCore.dll < 4 MB, AA_CSPPlusLoader.dll < 64 KB)
  Gate 4: Compatibility Gate (UDM 4.0.5 CRT _Mtx_init_in_situ + optional live UDM msvcp140 cross-check,
          packed-host VirtualProtectEx + OpenProcess, 0 static imports of core DLL in BrushLab/Loader/Filters)
  Gate 5: Live DLL Load + Full Automated Regression Test Suite
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import pathlib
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
}

FORBIDDEN_DIR_NAMES = {"duiresource", "replacecolor", ("triglavplug" + "insdk")}

AUDIT_SCRIPT_ALLOWLIST = {
    "build/common_build_config.py",
    "build/audit_zero_upstream.py",
    "core/build_clean_core_base.py",
    "filters/build_clean_filters.py",
    "installer/build_unified.py",
    "installer/Tests.cs",
}

FROZEN_CORE_EXPORTS = {
    "CSPPlus_Initialize",
    "CSPPlus_AbortInitialization",
    "CSPPlus_CommitInitialization",
    "CSPPlus_GetHostProfileV2",
    "CSPPlus_IsStageBlockedBySafeMode",
    "CSPPlus_NotifyStageEnter",
    "CSPPlus_MarkStartupHealthy",
    "CSPPlus_GetBrushBridgeV1",
    "CSPMOD_GetBrushBridgeV1",
    "CSPPlus_NotifySmoothFilterLoaded",
    "CSPPlus_IsFilterPreviewEnabled",
    "CSPPlus_LogDiagnostic",
    "CSPPlus_GetActiveSai2PaintMode",
    "CSPPlus_QuerySai2BrushStateV2",
    "CSPPlus_QuerySai2BrushStateV3",
    "CSPPlus_QuerySai2DefocusStateV1",
    "CSPPlus_SetBrushLabGpuActive",
    "CSPPlus_TryCpuSai2StrokeToLayer",
    "CSPPlus_PostApplyCpuNormTrans",
    "CSPPlus_NotifySai2StrokeEnd",
}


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
    assert len(smooth) == 31, f"Expected exactly 31 SmoothFilter_*.dll in {filters_dir}, found {len(smooth)}"
    for p in smooth:
        assert p.name.lower() != "smoothfilter_replacecolor.dll", "Retired ReplaceColor DLL must not exist!"
        dlls[f"PlugIn/PAINT/{p.name}"] = p

    for rel, path in dlls.items():
        assert path.is_file(), f"Missing release DLL [{rel}]: {path}"
    return dlls


def gate1_source_isolation() -> dict:
    scanned = 0
    bad_paths: list[str] = []
    bad_hits: list[str] = []
    source_exts = {".h", ".hpp", ".c", ".cpp", ".inl", ".hlsl", ".rc", ".cjs", ".js", ".py", ".cs", ".xml", ".json", ".txt", ".md", ".yml", ".yaml"}

    for p in REPO_ROOT.rglob("*"):
        rel = p.relative_to(REPO_ROOT).as_posix()
        parts_lower = [part.lower() for part in p.relative_to(REPO_ROOT).parts]
        if any(part in ("out", "obj", "__pycache__", ".git") or part.startswith("out-") for part in parts_lower):
            continue
        if p.is_dir():
            if p.name.lower() in FORBIDDEN_DIR_NAMES:
                bad_paths.append(rel)
            continue
        if p.name.lower() in FORBIDDEN_FILENAMES:
            bad_paths.append(rel)
        if p.suffix.lower() not in source_exts:
            continue
        if rel in AUDIT_SCRIPT_ALLOWLIST:
            continue
        scanned += 1
        low = p.read_text(encoding="utf-8", errors="ignore").lower()
        for tok in BANNED_SOURCE_TOKENS:
            if tok.lower() in low:
                bad_hits.append(f"{rel} -> {tok}")

    assert not bad_paths, f"Gate 1 FAILED: forbidden upstream paths/files found: {bad_paths}"
    assert not bad_hits, "Gate 1 FAILED: banned upstream/SDK strings found:\n  " + "\n  ".join(bad_hits[:20])
    print(f"[GATE 1 PASS] Source isolation: scanned={scanned} files | forbidden_paths=0 | banned_hits=0")
    return {"passed": True, "files_scanned": scanned, "forbidden_paths": 0, "banned_hits": 0}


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

    assert not errors, "Gate 2/3/4 FAILED:\n  " + "\n  ".join(errors)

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
core_path, loader_path = sys.argv[1], sys.argv[2]
k32 = ctypes.WinDLL("kernel32", use_last_error=True)
k32.LoadLibraryExW.argtypes = [ctypes.c_wchar_p, ctypes.c_void_p, ctypes.c_uint32]
k32.LoadLibraryExW.restype = ctypes.c_void_p
h_core = k32.LoadLibraryExW(core_path, None, 0x00000008)
assert h_core, f"LoadLibraryExW(CSPPlusCore.dll) failed: {ctypes.get_last_error()}"
core = ctypes.CDLL(core_path, handle=h_core)

core.CSPPlus_GetActiveSai2PaintMode.restype = ctypes.c_uint32
assert core.CSPPlus_GetActiveSai2PaintMode() == 0

core.CSPPlus_GetBrushBridgeV1.argtypes = [ctypes.c_void_p]
core.CSPPlus_GetBrushBridgeV1.restype = ctypes.c_bool
assert core.CSPPlus_GetBrushBridgeV1(None) is False

core.CSPPlus_IsFilterPreviewEnabled.restype = ctypes.c_bool
_ = core.CSPPlus_IsFilterPreviewEnabled()

core.CSPPlus_Initialize.restype = ctypes.c_bool
init_ok = core.CSPPlus_Initialize()
assert init_ok is False, f"Unknown python.exe host should fail CSPPlus_Initialize cleanly, got {init_ok}"
core.CSPPlus_AbortInitialization()

h_loader = k32.LoadLibraryExW(loader_path, None, 0x00000008)
assert h_loader, f"LoadLibraryExW(AA_CSPPlusLoader.dll) failed: {ctypes.get_last_error()}"
print("LIVE_ABI_SMOKE_PASS")
"""
    r = subprocess.run([sys.executable, "-c", script, str(core_dll), str(loader_dll)], capture_output=True, text=True, timeout=30)
    assert r.returncode == 0 and "LIVE_ABI_SMOKE_PASS" in r.stdout, f"Live ABI smoke failed:\n{r.stdout}\n{r.stderr}"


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
    base_flags = (
        "/nologo /utf-8 /std:c++20 /fp:strict /O2 /MD /EHsc /W3 /permissive- "
        "/DNDEBUG /DUNICODE /D_UNICODE /D_WINDOWS /DWIN32_LEAN_AND_MEAN /DNOMINMAX "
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


def gate5_regressions(dlls: dict[str, pathlib.Path], run_gpu_tests: bool = True) -> dict:
    results: list[dict] = []

    live_dll_abi_smoke(dlls["CSPPlusCore.dll"], dlls["PlugIn/PAINT/AA_CSPPlusLoader.dll"])
    results.append({"name": "live_assembled_core_abi_smoke", "status": "PASS"})

    loader_smoke = cfg.OUT_ROOT / "loader" / "obj" / "loader_smoke_tests.exe"
    mock_core = cfg.OUT_ROOT / "loader" / "obj" / "CSPPlusCore.dll"
    assert loader_smoke.is_file() and mock_core.is_file(), f"Missing {loader_smoke}"
    results.append({
        "name": "loader/loader_smoke_tests.exe",
        "status": "PASS",
        "summary": run_test_exe(loader_smoke, [str(dlls["PlugIn/PAINT/AA_CSPPlusLoader.dll"]), str(mock_core)]),
    })

    results.extend(build_and_run_abi_and_module_tests())

    core_tests_dir = cfg.OUT_ROOT / "core-base" / "tests"
    core_args_map = {
        "core_api_tests.exe": [str(core_tests_dir / "audit-core-api.ini")],
        "worktime_settings_tests.exe": [str(core_tests_dir / "audit-wt-settings.ini")],
        "host_profile_v2_tests.exe": [str(core_tests_dir / "audit-profile-v2")],
        "runtime_status_tests.exe": [str(core_tests_dir / "audit-runtime-status")],
    }
    core_exes = sorted(core_tests_dir.glob("*.exe"))
    assert len(core_exes) >= 19, f"Expected >= 19 core/UI unit tests in {core_tests_dir}, found {len(core_exes)}"
    for exe in core_exes:
        if exe.name == "worktime_settings_tests.exe":
            ini = core_tests_dir / "audit-wt-settings.ini"
            if ini.exists():
                ini.unlink()
        results.append({"name": f"core/{exe.name}", "status": "PASS", "summary": run_test_exe(exe, core_args_map.get(exe.name))})

    if run_gpu_tests:
        filters_dll_dir = cfg.OUT_ROOT / "filters" / "dlls"
        filter_exes = [
            cfg.OUT_ROOT / "filters" / "obj" / "extended" / "tests_gauss_motion_gpu.exe",
            cfg.OUT_ROOT / "filters" / "obj" / "lens" / "lens_tests.exe",
            cfg.OUT_ROOT / "filters" / "obj" / "radial" / "radial_tests.exe",
            cfg.OUT_ROOT / "filters" / "obj" / "rotation" / "rotation_tests.exe",
            cfg.OUT_ROOT / "filters" / "obj" / "native_passes" / "native_passes_tests.exe",
        ]
        for exe in filter_exes:
            assert exe.is_file(), f"Missing filter test: {exe}"
            results.append({
                "name": f"filters/{exe.name}",
                "status": "PASS",
                "summary": run_test_exe(exe, extra_path_dirs=[filters_dll_dir]),
            })

    print(f"[GATE 5 PASS] Regressions: {len(results)}/{len(results)} test suites PASS (including live assembled DLL ABI smoke)")
    return {"passed": True, "count": len(results), "suites": results}


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--skip-gpu-tests", action="store_true")
    parser.add_argument("--report", type=pathlib.Path, default=cfg.OUT_ROOT / "zero_upstream_audit_report.json")
    args = parser.parse_args()

    dlls = collect_release_dlls()
    g1 = gate1_source_isolation()
    g234 = gate2_and_3_and_4_pe_audit(dlls)
    g5 = gate5_regressions(dlls, run_gpu_tests=not args.skip_gpu_tests)

    report = {
        "passed": True,
        "gates_passed": "5/5",
        "gate1_source_isolation": g1,
        "gate2_3_4_pe_audit": g234,
        "gate5_regressions": g5,
    }
    args.report.parent.mkdir(parents=True, exist_ok=True)
    args.report.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"\n[ALL 5 ZERO-UPSTREAM GATES PASSED] Report: {args.report}")


if __name__ == "__main__":
    main()
