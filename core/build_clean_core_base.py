"""Clean-room Wave 2 standalone build, PE/CRT/VirtualProtectEx audit & full Channel B unit tests.

Builds standalone CSPPlusCore.dll exclusively from:
  - cspplus-clean/core/ (+ core/vhsv/)
  - cspplus-clean/ui/
  - cspplus-clean/include/ (read-only Wave 0 contracts)
  - cspplus-clean/filters/SmoothFilter_NativePasses/ (NativeFilterPassApi.h only)
  - third_party/minhook/ (BSD-2-Clause MinHook)
  - include/ (shared contracts & Profile v2 headers)

Enforces common_build_config.assert_clean_include_dirs(), /MD +
/D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR=1 (UDM 4.0.5 CRT gate), ZERO CSPMODVP.def
KERNEL32 proxy forwarders, exact 20 frozen CspPlusExports.h exports, and runs
all 19 Channel B unit tests against cspplus-clean sources.
"""
from __future__ import annotations

import argparse
import pathlib
import shutil
import subprocess
import sys

sys.stdout.reconfigure(encoding="utf-8")

CORE_DIR = pathlib.Path(__file__).resolve().parent
REPO_ROOT = CORE_DIR.parent
UI_DIR = REPO_ROOT / "ui"
INCLUDE_DIR = REPO_ROOT / "include"
FILTERS_NP_DIR = REPO_ROOT / "filters" / "SmoothFilter_NativePasses"
TESTS_ROOT = REPO_ROOT / "tests"
MINHOOK_DIR = REPO_ROOT / "third_party" / "minhook"
VHSV_SRC_DIR = CORE_DIR / "vhsv"

sys.path.insert(0, str(REPO_ROOT / "build"))
import common_build_config as cfg
import pefile

VC = cfg.find_vcvars64()
OUT_DIR = cfg.OUT_ROOT / "core-base"
OBJ_DIR = OUT_DIR / "obj"
TEST_SRC_DIR = OUT_DIR / "test_src"
TEST_BIN_DIR = OUT_DIR / "tests"
DLL_OUT = OUT_DIR / "CSPPlusCore.dll"

FROZEN_EXPORTS_20 = {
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

BANNED_PE_SUBSTRINGS = (
    b"CSPMOD.dll",
    b"CSPMODVP.dll",
    b"CSPMOD_SetStrData",
    b"CSPMOD_GetStrFromID",
    b"CSPMOD_ShowFunctionSettings",
    b"CSPMOD_GetFunctionSettings",
    b"CSPMOD_SaveFunctionSettings",
    b"CSPMOD_ApplyEffects",
    b"CSPMOD_CanApplyEffects",
    b"CSPMOD_ShowAbout",
    b"CSPMOD_EnsureMainWindowSubclass",
    b"CSPMOD_TryDispatchCustomAdjustmentCommand",
    b"CSPPlus_ShowNativeMessage",
    b"CSPPlus_ShowFunctionSettings",
    b"CSPPlus_ShutdownVhsv",
    b"CELSYS_Please",
    b"MMmmmoko",
    b"duilib",
    b"SkCanvas",
    b"SDL3",
    b"CatDui",
    b"TriglavPlugInSDK",
    b"Json::Value",
)

MINHOOK_C_SOURCES = [
    MINHOOK_DIR / "src" / "buffer.c",
    MINHOOK_DIR / "src" / "hook.c",
    MINHOOK_DIR / "src" / "trampoline.c",
    MINHOOK_DIR / "src" / "hde" / "hde32.c",
    MINHOOK_DIR / "src" / "hde" / "hde64.c",
]

CORE_FOUNDATION_CPP = [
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
]

CORE_COMPANION_CPP = [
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
    CORE_DIR / "Sai2BlendStub.cpp",
    CORE_DIR / "ColorPreviewDebounce.cpp",
    CORE_DIR / "NativeFilterPassModule.cpp",
    CORE_DIR / "TonalSmoothModule.cpp",
    CORE_DIR / "VhsvModule.cpp",
    VHSV_SRC_DIR / "color" / "vhsv.cpp",
    VHSV_SRC_DIR / "bridge" / "csp_snapshot.cpp",
    VHSV_SRC_DIR / "bridge" / "csp_hsv.cpp",
    UI_DIR / "WorkTimeSettings.cpp",
    UI_DIR / "CspPlusMenu.cpp",
]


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


def build_core_dll() -> tuple[list[pathlib.Path], dict[str, pathlib.Path]]:
    OBJ_DIR.mkdir(parents=True, exist_ok=True)
    inc_flags_list = cfg.assert_clean_include_dirs([
        INCLUDE_DIR,
        CORE_DIR,
        UI_DIR,
        VHSV_SRC_DIR,
        FILTERS_NP_DIR,
        MINHOOK_DIR / "include",
    ])
    inc_flags = " ".join(inc_flags_list)

    c_flags = (
        "/nologo /utf-8 /O2 /MD /W3 /DNDEBUG /DUNICODE /D_UNICODE /D_WINDOWS "
        f"/DWIN32_LEAN_AND_MEAN {inc_flags}"
    )
    cpp_flags = (
        "/nologo /utf-8 /std:c++20 /fp:strict /O2 /MD /EHsc /W3 /permissive- "
        "/DNDEBUG /DUNICODE /D_UNICODE /D_WINDOWS /DWIN32_LEAN_AND_MEAN /DNOMINMAX "
        f"/D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR=1 /DCSPPLUS_CORE_EXPORTS {inc_flags}"
    )

    cmds = ["@echo off", f'call "{VC}" >nul']
    mh_objs: list[pathlib.Path] = []
    for src in MINHOOK_C_SOURCES:
        obj = OBJ_DIR / f"mh_{src.stem}.obj"
        mh_objs.append(obj)
        cmds += [
            f'cl {c_flags} /c /Fo"{obj}" "{src}"',
            "if errorlevel 1 exit /b 1",
        ]

    all_cpp = CORE_FOUNDATION_CPP + CORE_COMPANION_CPP
    cpp_objs: dict[str, pathlib.Path] = {}
    for src in all_cpp:
        obj = OBJ_DIR / f"{src.stem}.obj"
        cpp_objs[src.stem] = obj
        cmds += [
            f'cl {cpp_flags} /c /Fo"{obj}" "{src}"',
            "if errorlevel 1 exit /b 1",
        ]

    all_obj_args = " ".join(f'"{p}"' for p in (mh_objs + list(cpp_objs.values())))
    cmds += [
        f'link /nologo /DLL /INCREMENTAL:NO /OUT:"{DLL_OUT}" {all_obj_args} '
        "user32.lib gdi32.lib advapi32.lib ole32.lib windowscodecs.lib "
        "uxtheme.lib dwmapi.lib comctl32.lib shell32.lib",
        "if errorlevel 1 exit /b 1",
    ]
    run_batch(OBJ_DIR / "build_core_dll.cmd", cmds, OUT_DIR)
    return mh_objs, cpp_objs


def audit_core_dll() -> None:
    assert DLL_OUT.exists(), f"Missing {DLL_OUT}"
    size = DLL_OUT.stat().st_size
    assert size < 4 * 1024 * 1024, f"CSPPlusCore.dll exceeds 4 MB budget: {size} B"

    pe = pefile.PE(str(DLL_OUT))
    exports = {
        e.name.decode("ascii", errors="replace")
        for e in pe.DIRECTORY_ENTRY_EXPORT.symbols
        if e.name
    }
    forwarders = [
        (e.name.decode("ascii", errors="replace"), e.forwarder.decode("ascii", errors="replace"))
        for e in pe.DIRECTORY_ENTRY_EXPORT.symbols
        if e.forwarder
    ]
    assert not forwarders, f"Forbidden export forwarders found: {forwarders[:10]}"

    missing_exp = FROZEN_EXPORTS_20 - exports
    extra_exp = exports - FROZEN_EXPORTS_20
    assert not missing_exp, f"Missing frozen CspPlusExports.h symbols: {sorted(missing_exp)}"
    assert not extra_exp, f"Unexpected extra exports in CSPPlusCore.dll: {sorted(extra_exp)}"

    imports_by_dll: dict[str, set[str]] = {}
    for entry in pe.DIRECTORY_ENTRY_IMPORT:
        dll = entry.dll.decode("ascii", errors="replace").lower()
        syms = {imp.name.decode("ascii", errors="replace") for imp in entry.imports if imp.name}
        imports_by_dll[dll] = syms

    # Zero static imports of legacy DLLs
    for forbidden_dll in ("cspmod.dll", "cspmodvp.dll", "sdl3.dll"):
        assert forbidden_dll not in imports_by_dll, f"Forbidden static import: {forbidden_dll}"

    # Packed-host VirtualProtectEx gate
    k32 = imports_by_dll.get("kernel32.dll", set())
    assert "VirtualProtectEx" in k32 and "OpenProcess" in k32, (
        f"Packed-host VirtualProtectEx gate failed! kernel32 has VirtualProtectEx={'VirtualProtectEx' in k32}, OpenProcess={'OpenProcess' in k32}"
    )

    # UDM 4.0.5 CRT gate: if _Mtx_lock imported from msvcp140.dll, _Mtx_init_in_situ MUST be imported
    msvcp = imports_by_dll.get("msvcp140.dll", set())
    if "_Mtx_lock" in msvcp:
        assert "_Mtx_init_in_situ" in msvcp, (
            "UDM 4.0.5 CRT gate FAILED: msvcp140._Mtx_lock imported without _Mtx_init_in_situ!"
        )

    # Banned ASCII & UTF-16LE strings check
    blob = DLL_OUT.read_bytes()
    for pat in BANNED_PE_SUBSTRINGS:
        assert pat not in blob, f"Banned ASCII string {pat!r} found in CSPPlusCore.dll"
        u16 = pat.decode("ascii").encode("utf-16le")
        assert u16 not in blob, f"Banned UTF-16LE string {pat!r} found in CSPPlusCore.dll"

    print(
        f"[CORE PE AUDIT OK] CSPPlusCore.dll ({size:,} B, {size / 1024:.1f} KB) | "
        f"exports={len(exports)}/20 exact | forwarders=0 | "
        f"VirtualProtectEx+OpenProcess=YES | msvcp140._Mtx_init_in_situ={'YES' if '_Mtx_init_in_situ' in msvcp else 'N/A'} | "
        f"0 banned strings"
    )


def stage_test_source(src_path: pathlib.Path) -> pathlib.Path:
    TEST_SRC_DIR.mkdir(parents=True, exist_ok=True)
    dst = TEST_SRC_DIR / src_path.name
    dst.write_text(src_path.read_text(encoding="utf-8"), encoding="utf-8")
    return dst


def build_and_run_all_tests(mh_objs: list[pathlib.Path]) -> None:
    TEST_BIN_DIR.mkdir(parents=True, exist_ok=True)
    inc_flags_list = cfg.assert_clean_include_dirs([
        INCLUDE_DIR,
        CORE_DIR,
        UI_DIR,
        VHSV_SRC_DIR,
        FILTERS_NP_DIR,
        MINHOOK_DIR / "include",
    ])
    inc_flags = " ".join(inc_flags_list)

    test_cpp_flags = (
        "/nologo /utf-8 /std:c++20 /fp:strict /O2 /MD /EHsc /W3 /permissive- "
        "/DNDEBUG /DUNICODE /D_UNICODE /D_WINDOWS /DWIN32_LEAN_AND_MEAN /DNOMINMAX "
        f"/D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR=1 {inc_flags}"
    )

    # Compile non-export test helper objects (without /DCSPPLUS_CORE_EXPORTS)
    helper_obj_dir = TEST_BIN_DIR / "helper_objs"
    helper_obj_dir.mkdir(parents=True, exist_ok=True)
    helper_sources = [
        CORE_DIR / "CspVirtualProtect.cpp",
        CORE_DIR / "CspPlusHooks.cpp",
        CORE_DIR / "CspPlusAddresses.cpp",
        CORE_DIR / "CspPlusHost.cpp",
        CORE_DIR / "CspPlusStrings.cpp",
        CORE_DIR / "CspPlusModules.cpp",
        CORE_DIR / "HostProfileSession.cpp",
        UI_DIR / "NativeMessageBox.cpp",
    ]
    helper_objs: dict[str, pathlib.Path] = {}
    cmds = ["@echo off", f'call "{VC}" >nul']
    for src in helper_sources:
        obj = helper_obj_dir / f"{src.stem}.obj"
        helper_objs[src.stem] = obj
        cmds += [
            f'cl {test_cpp_flags} /c /Fo"{obj}" "{src}"',
            "if errorlevel 1 exit /b 1",
        ]

    q = lambda paths: " ".join(f'"{p}"' for p in paths)
    core_link_full = q(mh_objs + list(helper_objs.values()))
    core_link_no_vp = q(mh_objs + [v for k, v in helper_objs.items() if k != "CspVirtualProtect"])

    # 1. New core_api_tests
    core_api_exe = TEST_BIN_DIR / "core_api_tests.exe"
    cmds += [
        f'cl {test_cpp_flags} "{CORE_DIR / "core_api_tests.cpp"}" {core_link_full} '
        f'/Fe:"{core_api_exe}" /link /INCREMENTAL:NO user32.lib gdi32.lib advapi32.lib comctl32.lib',
        "if errorlevel 1 exit /b 1",
        f'"{core_api_exe}" "{TEST_BIN_DIR / "core-api-test.ini"}"',
        "if errorlevel 1 exit /b 1",
    ]

    # 2. native_wheel_surface_tests (against core/vhsv/)
    vhsv_test = stage_test_source(TESTS_ROOT / "native_wheel_surface_tests.cpp")
    vhsv_exe = TEST_BIN_DIR / "native_wheel_surface_tests.exe"
    cmds += [
        f'cl {test_cpp_flags} "{vhsv_test}" "{VHSV_SRC_DIR / "color" / "vhsv.cpp"}" '
        f'"{VHSV_SRC_DIR / "bridge" / "csp_hsv.cpp"}" /Fe:"{vhsv_exe}" /link /INCREMENTAL:NO',
        "if errorlevel 1 exit /b 1",
        f'"{vhsv_exe}"',
        "if errorlevel 1 exit /b 1",
    ]

    # 3. worktime_settings_tests (against clean ui/WorkTimeSettings.cpp + core services, ZERO CSPMOD.dll)
    wt_test = stage_test_source(TESTS_ROOT / "worktime_settings_tests.cpp")
    wt_exe = TEST_BIN_DIR / "worktime_settings_tests.exe"
    wt_ini = TEST_BIN_DIR / "settings-test.ini"
    cmds += [
        f'if exist "{wt_ini}" del /f /q "{wt_ini}"',
        f'cl {test_cpp_flags} "{wt_test}" {core_link_full} '
        f'/Fe:"{wt_exe}" /link /INCREMENTAL:NO user32.lib gdi32.lib advapi32.lib ole32.lib windowscodecs.lib uxtheme.lib dwmapi.lib comctl32.lib',
        "if errorlevel 1 exit /b 1",
        f'"{wt_exe}" "{wt_ini}"',
        "if errorlevel 1 exit /b 1",
    ]

    # 4. cspplus_menu_flip_tests (against clean ui/CspPlusMenu.cpp + core services, ZERO CSPMOD.dll)
    menu_test = stage_test_source(TESTS_ROOT / "cspplus_menu_flip_tests.cpp")
    menu_exe = TEST_BIN_DIR / "cspplus_menu_flip_tests.exe"
    cmds += [
        f'cl {test_cpp_flags} "{menu_test}" {core_link_no_vp} '
        f'/Fe:"{menu_exe}" /link /INCREMENTAL:NO user32.lib gdi32.lib advapi32.lib comctl32.lib',
        "if errorlevel 1 exit /b 1",
        f'"{menu_exe}"',
        "if errorlevel 1 exit /b 1",
    ]

    # 5..19. All remaining 15 Channel B unit tests staged into TEST_SRC_DIR so includes resolve strictly to core/
    remaining_tests = [
        ("color_preview_debounce_tests", ""),
        ("host_profile_v2_tests", f' "{TEST_BIN_DIR / "profile-v2-test"}"'),
        ("idle_gate_tests", ""),
        ("duration_format_tests", ""),
        ("layer_label_style_tests", ""),
        ("canvas_flip_tests", ""),
        ("history_optimize_tests", ""),
        ("scrollbar_hide_tests", ""),
        ("mix_palette_tests", ""),
        ("blend_mode_preview_tests", ""),
        ("brush_size_hud_tests", ""),
        ("navigator_preview_tests", ""),
        ("search_box_popup_tests", ""),
        ("tonal_smooth_tests", ""),
        ("runtime_status_tests", f' "{TEST_BIN_DIR / "runtime-status-test"}"'),
    ]
    for name, args in remaining_tests:
        staged = stage_test_source(TESTS_ROOT / f"{name}.cpp")
        exe = TEST_BIN_DIR / f"{name}.exe"
        cmds += [
            f'cl {test_cpp_flags} "{staged}" /Fe:"{exe}" /link /INCREMENTAL:NO user32.lib',
            "if errorlevel 1 exit /b 1",
            f'"{exe}"{args}',
            "if errorlevel 1 exit /b 1",
        ]

    run_batch(TEST_BIN_DIR / "run_all_core_tests.cmd", cmds, TEST_BIN_DIR)
    print("\n[ALL 19 CHANNEL B UNIT TESTS PASSED]")


def build_minhook_objs() -> list[pathlib.Path]:
    OBJ_DIR.mkdir(parents=True, exist_ok=True)
    inc_flags = " ".join(cfg.assert_clean_include_dirs([MINHOOK_DIR / "include"]))
    c_flags = (
        "/nologo /utf-8 /O2 /MD /W3 /DNDEBUG /DUNICODE /D_UNICODE /D_WINDOWS "
        f"/DWIN32_LEAN_AND_MEAN /D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR=1 {inc_flags}"
    )
    cmds = ["@echo off", f'call "{VC}" >nul']
    mh_objs: list[pathlib.Path] = []
    for src in MINHOOK_C_SOURCES:
        obj = OBJ_DIR / f"mh_{src.stem}.obj"
        mh_objs.append(obj)
        cmds += [
            f'cl {c_flags} /c /Fo"{obj}" "{src}"',
            "if errorlevel 1 exit /b 1",
        ]
    run_batch(OBJ_DIR / "build_mh.cmd", cmds, OUT_DIR)
    return mh_objs


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--tests-only", action="store_true", help="Compile MinHook and run all 19 core/UI/VHSV unit tests")
    args = ap.parse_args()
    if args.tests_only:
        mh_objs = build_minhook_objs()
        build_and_run_all_tests(mh_objs)
    else:
        mh_objs, _ = build_core_dll()
        audit_core_dll()
        build_and_run_all_tests(mh_objs)
    print("\n[CORE BASE TESTS COMPLETE] 19/19 unit tests green!")


if __name__ == "__main__":
    main()
