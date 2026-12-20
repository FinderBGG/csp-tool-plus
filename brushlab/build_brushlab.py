"""Portable clean-repository build, test inventory runner & PE/ABI audit script for CSP_BrushLab.dll.

Builds CSP_BrushLab.dll exclusively from in-repo sources:
  - brushlab/
  - include/
  - modules/color_mix/
  - third_party/minhook/

B09: Precompiled DXBC shader header is generated strictly out-of-tree under
     <out_dir>/generated/VramDabShaderBytecode.gen.h (prioritized first in /I)
     so clean and read-only source-tree builds never modify tracked files.
B07: Enforces complete classification of all *test*.cpp files via brushlab/test_inventory.json,
     runs GPU-free CPU unit tests by default (or via --cpu-tests), keeps --gpu-tests separate,
     refuses silent skipping of any required test file, and compiles all tests with /UNDEBUG
     (never /DNDEBUG) plus a runtime assertion negative-control check.

Never modifies live host installations or terminates running processes.
"""
from __future__ import annotations

import argparse
import ctypes
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

sys.stdout.reconfigure(encoding="utf-8")

HERE = Path(__file__).resolve().parent
REPO_ROOT = HERE.parent

sys.path.insert(0, str(REPO_ROOT / "build"))
import common_build_config as cfg
import pefile

INCLUDE_DIR = cfg.INCLUDE_DIR
MINHOOK_DIR = cfg.THIRD_PARTY_MINHOOK
COLOR_MIX_DIR = REPO_ROOT / "modules" / "color_mix"
BRUSH_BRIDGE_DIR = REPO_ROOT / "modules" / "brush_bridge"
INVENTORY_PATH = HERE / "test_inventory.json"

PROD_UNITS = [
    "Plugin.cpp", "PanelEntry.cpp", "SdkAdapter.cpp", "Panel.cpp", "PanelLifetime.cpp",
    "AutoDrawControl.cpp", "HostIdentity.cpp", "BrushHostProfileV2.cpp", "Lifecycle.cpp", "Runtime.cpp",
    "EarlyMouseCapture.cpp", "InputTrace.cpp", "TipCursor.cpp", "MouseBridge.cpp",
    "StylusBridge.cpp",
    "NativeStrokeObserve.cpp", "TabWindowExperiment.cpp", "NativeDocumentRefs.cpp",
    "NativeDocumentReader.cpp", "NativeDocumentAccess.cpp", "DocumentProbe.cpp",
    "DocumentPublication.cpp", "DocumentWindow.cpp", "RegionTail.cpp",
    "CanvasSurface.cpp", "LiveCanvasGuide.cpp", "PassiveTelemetry.cpp",
    "VramHostEngine.cpp", "LiquifyAccelerator.cpp", "SemanticAutoResolver.cpp",
]

MINHOOK_FILES = ["src/buffer.c", "src/hook.c", "src/trampoline.c", "src/hde/hde64.c"]
VERSION_TUPLE = (0, 155, 0, 0)
BUILD_ID = "r223_clean"


def sha256(p: Path) -> str:
    h = hashlib.sha256()
    with p.open("rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def require_gate(cond: bool, msg: str) -> None:
    if not cond:
        raise RuntimeError(msg)


def run_vc(cwd: Path, name: str, cmds: list[list[str]], timeout: int = 300) -> None:
    cwd.mkdir(parents=True, exist_ok=True)
    script = cwd / f"{name}.cmd"
    vcvars = cfg.find_vcvars64()
    lines = ["@echo off", f'call "{vcvars}" >nul', "if not %errorlevel%==0 exit /b 90"]
    for c in cmds:
        lines.append(subprocess.list2cmdline([str(x) for x in c]))
        lines.append("if not %errorlevel%==0 exit /b 91")
    lines.append("exit /b 0")
    script.write_text("\n".join(lines) + "\n", encoding="utf-8")
    log = cwd / f"{name}.log"
    env = dict(os.environ, VSLANG="1033")
    with log.open("wb") as f:
        r = subprocess.run(
            ["cmd", "/d", "/c", str(script)],
            cwd=str(cwd),
            env=env,
            stdout=f,
            stderr=subprocess.STDOUT,
            timeout=timeout,
        )
    if r.returncode != 0:
        tail = log.read_text(encoding="utf-8", errors="replace")[-4000:]
        raise RuntimeError(f"VC step '{name}' failed ({r.returncode}):\n{tail}")


def ensure_precompiled_shaders(out_dir: Path, force: bool = False, update_tracked: bool = False) -> Path:
    tool = HERE / "tools" / "precompile_vram_shaders.py"
    shader_h = HERE / "VramDabShader.h"
    require_gate(tool.is_file(), f"Missing shader precompiler tool: {tool}")
    require_gate(shader_h.is_file(), f"Missing HLSL source header: {shader_h}")

    gen_dir = out_dir / "generated"
    gen_dir.mkdir(parents=True, exist_ok=True)
    gen_h = gen_dir / "VramDabShaderBytecode.gen.h"

    cmd = [sys.executable, str(tool), "--out", str(gen_h)]
    if force:
        cmd.append("--force")
    print(f"[dxbc] ensuring out-of-tree precompiled shaders -> {gen_h}", flush=True)
    subprocess.run(cmd, check=True)
    require_gate(gen_h.is_file(), f"Shader precompiler did not emit expected header: {gen_h}")

    if update_tracked:
        upd_cmd = [sys.executable, str(tool), "--update-tracked"]
        if force:
            upd_cmd.append("--force")
        print("[dxbc] --update-tracked requested: refreshing brushlab/VramDabShaderBytecode.gen.h", flush=True)
        subprocess.run(upd_cmd, check=True)

    return gen_dir


def load_and_verify_test_inventory() -> dict:
    require_gate(INVENTORY_PATH.is_file(), f"Missing BrushLab test inventory: {INVENTORY_PATH}")
    inv = json.loads(INVENTORY_PATH.read_text(encoding="utf-8"))
    entries = inv.get("test_files")
    require_gate(isinstance(entries, list) and len(entries) > 0, "Invalid or empty test_inventory.json")

    inv_paths = [e["path"] for e in entries]
    require_gate(len(inv_paths) == len(set(inv_paths)), "Duplicate path entries in test_inventory.json")
    inv_set = set(inv_paths)

    disk_set = {
        p.relative_to(HERE).as_posix()
        for p in sorted(HERE.rglob("*.cpp"))
        if "test" in p.name.lower()
    }
    unclassified = sorted(disk_set - inv_set)
    missing_from_disk = sorted(inv_set - disk_set)
    require_gate(
        not unclassified,
        f"Unclassified *test*.cpp file(s) not listed in test_inventory.json: {unclassified}",
    )
    require_gate(
        not missing_from_disk,
        f"test_inventory.json references missing file(s) absent from brushlab/: {missing_from_disk}",
    )

    for e in entries:
        if e.get("required"):
            src = HERE / e["path"]
            require_gate(src.is_file(), f"Required BrushLab test source missing: {src}")
            for extra in e.get("extra_sources", []):
                ep = HERE / extra
                require_gate(ep.is_file(), f"Required extra source '{extra}' for test '{e['path']}' missing: {ep}")
            for hdll in e.get("helper_dlls", []):
                hp = HERE / hdll["source"]
                require_gate(hp.is_file(), f"Required helper DLL source '{hdll['source']}' for test '{e['path']}' missing: {hp}")
    return inv


def compile_minhook_and_asm(out_dir: Path, obj_dir: Path, clean: bool) -> tuple[list[Path], list[Path]]:
    obj_dir.mkdir(parents=True, exist_ok=True)
    vendor_cmds: list[list[str]] = []
    vendor_objs: list[Path] = []
    for rel in MINHOOK_FILES:
        src = MINHOOK_DIR / rel
        require_gate(src.is_file(), f"Missing MinHook source: {src}")
        obj = obj_dir / (Path(rel).stem + ".obj")
        vendor_objs.append(obj)
        if clean or not obj.exists() or src.stat().st_mtime > obj.stat().st_mtime:
            vendor_cmds.append([
                "cl", "/nologo", "/O2", "/MD", "/TC", "/c",
                "/D_WINDOWS", "/D_WIN32_WINNT=0x0A00",
                f"/I{MINHOOK_DIR / 'include'}", str(src), f"/Fo:{obj}",
            ])
    if vendor_cmds:
        run_vc(out_dir, "vendor", vendor_cmds)

    asm_src = HERE / "VramDab2DStub.asm"
    asm_objs: list[Path] = []
    if asm_src.is_file():
        asm_obj = obj_dir / "VramDab2DStub.obj"
        asm_objs.append(asm_obj)
        if clean or not asm_obj.exists() or asm_src.stat().st_mtime > asm_obj.stat().st_mtime:
            run_vc(out_dir, "asm", [["ml64", "/nologo", "/c", f"/Fo{asm_obj}", str(asm_src)]])
    return vendor_objs, asm_objs


def build_dll(out_dir: Path, clean: bool = False, update_tracked_shaders: bool = False) -> Path:
    t0 = time.perf_counter()
    if clean and out_dir.exists():
        shutil.rmtree(out_dir)
    obj_dir = out_dir / "obj"
    obj_dir.mkdir(parents=True, exist_ok=True)

    # B09: Generate DXBC bytecode strictly out-of-tree under <out_dir>/generated/.
    gen_dir = ensure_precompiled_shaders(out_dir, force=clean, update_tracked=update_tracked_shaders)

    inc_dirs = [gen_dir, HERE, INCLUDE_DIR, COLOR_MIX_DIR, MINHOOK_DIR / "include", MINHOOK_DIR / "src" / "hde"]
    cfg.assert_clean_include_dirs(inc_dirs)

    # 1 & 2. MinHook C objects + x64 MASM thunks
    vendor_objs, asm_objs = compile_minhook_and_asm(out_dir, obj_dir, clean=clean)

    # 3. Production C++ units
    active_units: list[Path] = []
    for u in PROD_UNITS:
        p = HERE / u
        require_gate(p.is_file(), f"Missing production BrushLab unit: {p}")
        active_units.append(p)
    prod_objs = [obj_dir / (s.stem + ".obj") for s in active_units]
    flags = [
        "/nologo", "/utf-8", "/std:c++17", "/EHsc", "/MD", "/O2", "/W4", "/MP",
        "/D_WINDOWS", "/DUNICODE", "/D_UNICODE", "/DNOMINMAX", "/D_WIN32_WINNT=0x0A00",
        "/D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR=1",
        "/DBRUSHLAB_LAYER_PATH_SITES", "/DBRUSHLAB_DOCUMENT_REGISTRY_EXPERIMENT",
        "/DBRUSHLAB_DOCUMENT_ROUTE_EXPERIMENT", "/DBRUSHLAB_OPT_IN_MOVE_COST",
        "/DBRUSHLAB_TAB_DELIVERY_EXPERIMENT", "/DBRUSHLAB_ENABLE_DAB2D_ASM",
        f"/d1trimfile:{REPO_ROOT}\\",
        f"/d1trimfile:{out_dir}\\",
        *(f"/I{d}" for d in inc_dirs),
        f"/DBRUSHLAB_BUILD_ID={BUILD_ID}",
        f"/Fo:{obj_dir}\\", "/c",
    ]
    print(f"[brushlab] compiling {len(active_units)} C++ units (generated header first: {gen_dir})...", flush=True)
    run_vc(out_dir, "compile", [["cl", *flags, *[str(s) for s in active_units]]])

    # 4. Version resource & link
    v0, v1, v2, v3 = VERSION_TUPLE
    rc_file = out_dir / "BrushLab.rc"
    rc_file.write_text(
        f"""#include <windows.h>
1 VERSIONINFO
FILEVERSION {v0},{v1},{v2},{v3}
PRODUCTVERSION {v0},{v1},{v2},{v3}
FILETYPE VFT_DLL
BEGIN
 BLOCK "StringFileInfo"
 BEGIN
  BLOCK "040904b0"
  BEGIN
   VALUE "FileDescription", "CSP Tool PLUS BrushLab Engine\\0"
   VALUE "FileVersion", "{v0}.{v1}.{v2}.{v3}\\0"
   VALUE "InternalName", "CSP_BrushLab\\0"
   VALUE "OriginalFilename", "CSP_BrushLab.dll\\0"
   VALUE "ProductName", "CSP Tool PLUS\\0"
  END
 END
 BLOCK "VarFileInfo"
 BEGIN
  VALUE "Translation", 0x0409, 1200
 END
END
""",
        encoding="utf-8",
    )

    dll = out_dir / "CSP_BrushLab.dll"
    run_vc(out_dir, "link", [
        ["rc", "/nologo", "/fo", str(out_dir / "BrushLab.res"), str(rc_file)],
        [
            "cl", "/nologo", "/MD", "/LD",
            *[str(o) for o in prod_objs], *[str(o) for o in vendor_objs], *[str(o) for o in asm_objs],
            str(out_dir / "BrushLab.res"),
            f"/Fe:{dll}",
            "/link", "/INCREMENTAL:NO",
            "user32.lib", "gdi32.lib", "comctl32.lib", "bcrypt.lib", "version.lib",
            "d3d11.lib", "d3dcompiler.lib", "d2d1.lib", "dcomp.lib", "dxgi.lib",
        ],
    ])

    # 5. PE, CRT & ABI smoke audit (explicit RuntimeError — never stripped under python -O!)
    pe = pefile.PE(str(dll))
    exports = [v.name.decode() for v in pe.DIRECTORY_ENTRY_EXPORT.symbols if v.name]
    imports = sorted({v.dll.decode().lower() for v in pe.DIRECTORY_ENTRY_IMPORT})
    msvcp_syms: set[str] = set()
    k32_syms: set[str] = set()
    for imp_entry in pe.DIRECTORY_ENTRY_IMPORT:
        name = imp_entry.dll.decode().lower()
        if name == "msvcp140.dll":
            msvcp_syms.update(imp.name.decode() for imp in imp_entry.imports if imp.name)
        elif name == "kernel32.dll":
            k32_syms.update(imp.name.decode() for imp in imp_entry.imports if imp.name)
    pe.close()

    expected_exports = [
        "CSPBrushLab_ApplyOptimizationSettingsV1",
        "CSPBrushLab_OpenPanelV1",
        "CSPBrushLab_QueryOptimizationStateV1",
        "TriglavPluginCall",
    ]
    require_gate(sorted(exports) == expected_exports, f"Unexpected exports: {exports}")
    require_gate(
        not any("cspmod" in n or "csppluscore" in n for n in imports),
        f"Unexpected direct core import: {imports}",
    )
    require_gate(
        "VirtualProtectEx" in k32_syms and "OpenProcess" in k32_syms,
        "Missing VirtualProtectEx/OpenProcess in kernel32 imports",
    )
    if "_Mtx_lock" in msvcp_syms:
        require_gate("_Mtx_init_in_situ" in msvcp_syms, "Missing _Mtx_init_in_situ (UDM CRT gate)")

    # S01: Scan release CSP_BrushLab.dll for any UTF-8/ASCII or UTF-16LE absolute local drive paths.
    dll_bytes = dll.read_bytes()
    utf16_abs_hits = [
        m.group(0).decode("utf-16le", errors="ignore")
        for m in re.finditer(rb"(?i)[a-z]\x00:\x00(?:\\|/)\x00(?:[ -~]\x00){4,260}", dll_bytes)
    ]
    ascii_abs_hits = [
        m.group(0).decode("ascii", errors="ignore")
        for m in re.finditer(rb"(?i)[a-z]:(?:\\|/)[A-Za-z0-9_.\-\\ /]{4,240}", dll_bytes)
    ]
    require_gate(
        len(utf16_abs_hits) == 0 and len(ascii_abs_hits) == 0,
        f"S01 violation: absolute drive path(s) leaked into release {dll.name}: "
        f"utf16={utf16_abs_hits[:8]} ascii={ascii_abs_hits[:8]}",
    )
    print(f"[BRUSHLAB S01 GATE OK] 0 UTF-8/UTF-16 absolute drive paths in {dll.name}", flush=True)

    # Unknown-host Triglav ABI smoke check
    loaded = ctypes.WinDLL(str(dll), use_last_error=True)
    entry = loaded.TriglavPluginCall
    entry.argtypes = [
        ctypes.POINTER(ctypes.c_long),
        ctypes.POINTER(ctypes.c_void_p),
        ctypes.c_long,
        ctypes.c_void_p,
        ctypes.c_void_p,
    ]
    entry.restype = None
    result, context, server = ctypes.c_long(123), ctypes.c_void_p(), ctypes.create_string_buffer(4104)
    entry(ctypes.byref(result), ctypes.byref(context), 0x101, server, None)
    require_gate(result.value == -1 and not context.value, "Malformed server not refused")
    mod_rec = (ctypes.c_uint64 * 4)(1, 2, 3, 0)
    host_obj = ctypes.c_uint64(0x1234)
    ctypes.memmove(ctypes.addressof(server) + 0x0000, ctypes.byref(ctypes.c_uint64(ctypes.addressof(mod_rec))), 8)
    ctypes.memmove(ctypes.addressof(server) + 0x1000, ctypes.byref(ctypes.c_uint64(ctypes.addressof(host_obj))), 8)
    result.value = 123
    entry(ctypes.byref(result), ctypes.byref(context), 0x101, server, None)
    require_gate(
        result.value == 0 and not context.value,
        "Unsupported Triglav host must silently succeed with null context",
    )

    dt = time.perf_counter() - t0
    print(f"[BRUSHLAB BUILD OK] {dll} | {dll.stat().st_size:,} B | sha256={sha256(dll)} | {dt:.1f}s")
    return dll


def assert_test_flags_keep_asserts(flags: list[str]) -> None:
    for f in flags:
        if f.upper() in ("/DNDEBUG", "-DNDEBUG", "/DNDEBUG=1"):
            raise RuntimeError(f"B07 violation: test compile flags must never define NDEBUG ({f})")
    require_gate("/UNDEBUG" in flags, "B07 violation: test compile flags must explicitly pass /UNDEBUG")


def run_test_category(
    out_dir: Path,
    inv: dict,
    category: str,
    gen_dir: Path,
    vendor_objs: list[Path],
    asm_objs: list[Path],
) -> list[dict]:
    entries = [e for e in inv["test_files"] if e["category"] == category]
    require_gate(len(entries) > 0, f"No test entries declared for category '{category}'")

    suite_root = out_dir / ("cpu-tests" if category == "cpu_unit_suite" else "gpu-tests")
    suite_root.mkdir(parents=True, exist_ok=True)

    base_inc_dirs = [gen_dir, HERE, INCLUDE_DIR, COLOR_MIX_DIR, MINHOOK_DIR / "include", MINHOOK_DIR / "src" / "hde"]
    cfg.assert_clean_include_dirs(base_inc_dirs)

    common_flags = [
        "/nologo", "/utf-8", "/std:c++17", "/EHsc", "/MD", "/O2", "/W3", "/UNDEBUG",
        "/DBRUSHLAB_TEST_BUILD",
        "/D_WINDOWS", "/DUNICODE", "/D_UNICODE", "/DNOMINMAX", "/D_WIN32_WINNT=0x0A00",
        "/D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR=1",
        *(f"/I{d}" for d in base_inc_dirs),
    ]
    assert_test_flags_keep_asserts(common_flags)

    link_libs = [
        "user32.lib", "gdi32.lib", "comctl32.lib", "bcrypt.lib", "version.lib",
        "d3d11.lib", "d3dcompiler.lib", "d2d1.lib", "dcomp.lib", "dxgi.lib",
    ]

    # Cache compiled extra_source .obj files per (source, defines_tuple) to avoid redundant recompilation.
    shared_obj_dir = suite_root / "_shared_obj"
    shared_obj_dir.mkdir(parents=True, exist_ok=True)
    compiled_extra_cache: dict[tuple[str, tuple[str, ...]], Path] = {}

    def get_extra_obj(rel_src: str, defs: tuple[str, ...]) -> Path:
        key = (rel_src, defs)
        if key in compiled_extra_cache:
            return compiled_extra_cache[key]
        src_path = HERE / rel_src
        require_gate(src_path.is_file(), f"Missing required extra test source: {src_path}")
        tag = hashlib.sha256(f"{rel_src}|{'|'.join(defs)}".encode("utf-8")).hexdigest()[:10]
        obj_path = shared_obj_dir / f"{src_path.stem}_{tag}.obj"
        if not obj_path.exists() or src_path.stat().st_mtime > obj_path.stat().st_mtime:
            def_flags = [f"/D{d}" for d in defs]
            run_vc(
                shared_obj_dir,
                f"obj_{src_path.stem}_{tag}",
                [["cl", *common_flags, *def_flags, "/c", str(src_path), f"/Fo:{obj_path}"]],
            )
        compiled_extra_cache[key] = obj_path
        return obj_path

    results: list[dict] = []
    for e in entries:
        suite_id = e["suite_id"]
        src = HERE / e["path"]
        require_gate(src.is_file(), f"Required test source missing (silent skip forbidden): {src}")

        cdir = suite_root / suite_id
        cdir.mkdir(parents=True, exist_ok=True)
        exe = cdir / f"{suite_id}.exe"

        defs = tuple(e.get("defines", []))
        def_flags = [f"/D{d}" for d in defs]
        extra_inc: list[str] = []
        if e.get("needs_brush_bridge_include"):
            cfg.assert_clean_include_dirs([BRUSH_BRIDGE_DIR])
            extra_inc.append(f"/I{BRUSH_BRIDGE_DIR}")

        tu_flags = [*common_flags, *def_flags, *extra_inc]
        assert_test_flags_keep_asserts(tu_flags)

        extra_objs = [get_extra_obj(x, defs) for x in e.get("extra_sources", [])]
        if e.get("needs_minhook"):
            extra_objs.extend(vendor_objs)
        if e.get("needs_asm"):
            extra_objs.extend(asm_objs)

        t0 = time.perf_counter()
        main_obj = cdir / f"{suite_id}.obj"
        build_cmds: list[list[str]] = [
            ["cl", *tu_flags, "/c", str(src), f"/Fo:{main_obj}"],
            [
                "cl", "/nologo", "/MD",
                str(main_obj), *[str(o) for o in extra_objs],
                f"/Fe:{exe}", "/link", "/INCREMENTAL:NO", *link_libs,
            ],
        ]
        for idx, hdll in enumerate(e.get("helper_dlls", [])):
            hsrc = HERE / hdll["source"]
            require_gate(hsrc.is_file(), f"Required helper DLL source missing: {hsrc}")
            hout = cdir / hdll["output"]
            hout.parent.mkdir(parents=True, exist_ok=True)
            hobj = cdir / f"helper_dll_{idx}.obj"
            hdefs = [f"/D{d}" for d in hdll.get("defines", [])]
            build_cmds.append(["cl", *common_flags, *hdefs, "/c", str(hsrc), f"/Fo:{hobj}"])
            build_cmds.append([
                "cl", "/nologo", "/MD", "/LD",
                str(hobj), f"/Fe:{hout}", "/link", "/INCREMENTAL:NO", "user32.lib",
            ])
        run_vc(cdir, f"build_{suite_id}", build_cmds)

        run_args = [str(exe)]
        for arg in e.get("args", []):
            if arg == "{TEMP_DIR}":
                td = cdir / "work"
                if td.exists():
                    shutil.rmtree(td)
                td.mkdir(parents=True, exist_ok=True)
                run_args.append(str(td))
            else:
                run_args.append(arg)

        r = subprocess.run(
            run_args,
            cwd=str(cdir),
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=180,
        )
        if r.returncode != 0:
            raise RuntimeError(
                f"BrushLab test '{suite_id}' ({e['path']}) FAILED (rc={r.returncode}):\n"
                f"STDOUT:\n{r.stdout}\nSTDERR:\n{r.stderr}"
            )
        out_lines = [ln.strip() for ln in r.stdout.splitlines() if ln.strip()]
        summary = out_lines[-1] if out_lines else "PASS"

        # Negative control check: prove /UNDEBUG kept standard assert() active under /O2!
        neg_verified = None
        neg_arg = e.get("negative_control_arg")
        if neg_arg:
            nr = subprocess.run(
                [str(exe), neg_arg],
                cwd=str(cdir),
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
                timeout=30,
            )
            require_gate(
                nr.returncode != 0,
                f"B07 negative-control FAILED for {suite_id}: {neg_arg} returned 0 (assert() was stripped!)",
            )
            neg_verified = {"arg": neg_arg, "returncode": nr.returncode, "passed": True}

        dt = time.perf_counter() - t0
        label = "CPU" if category == "cpu_unit_suite" else "GPU"
        neg_note = f" | assert-neg-ctrl rc={neg_verified['returncode']} PASS" if neg_verified else ""
        print(f"[BRUSHLAB {label} TEST OK] {suite_id} ({dt:.1f}s){neg_note}: {summary}", flush=True)
        results.append({
            "suite_id": suite_id,
            "path": e["path"],
            "category": category,
            "coverage_areas": e.get("coverage_areas", []),
            "uses_std_assert": bool(e.get("uses_std_assert")),
            "ndebug_disabled": True,
            "negative_control": neg_verified,
            "status": "PASS",
            "duration_s": round(dt, 2),
            "summary": summary,
        })
    return results


def write_test_results(out_dir: Path, inv: dict, cpu_results: list[dict], gpu_results: list[dict]) -> Path:
    executed_paths = {r["path"] for r in cpu_results + gpu_results}
    by_category: dict[str, list[str]] = {}
    for e in inv["test_files"]:
        by_category.setdefault(e["category"], []).append(e["path"])
    report = {
        "schema": 1,
        "inventory_total_test_files": len(inv["test_files"]),
        "counts_by_category": {k: len(v) for k, v in sorted(by_category.items())},
        "compiled_and_executed_count": len(executed_paths),
        "cpu_suites_passed": len(cpu_results),
        "gpu_suites_passed": len(gpu_results),
        "coverage_matrix": inv["coverage_matrix"],
        "cpu_results": cpu_results,
        "gpu_results": gpu_results,
        "not_executed_in_this_run": [
            {"path": e["path"], "category": e["category"], "notes": e.get("notes", "")}
            for e in inv["test_files"]
            if e["path"] not in executed_paths
        ],
    }
    report_path = out_dir / "test_results.json"
    report_path.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    return report_path


def main() -> None:
    ap = argparse.ArgumentParser(description="Build CSP_BrushLab.dll and run BrushLab CPU/GPU test suites.")
    ap.add_argument("--clean", action="store_true", help="Clean output directory before building.")
    ap.add_argument("--out-dir", type=Path, default=None, help="Override output directory (default: out/brushlab).")
    ap.add_argument(
        "--cpu-tests",
        action="store_true",
        help="Run standalone GPU-free CPU unit tests (also enabled by default unless --skip-cpu-tests is given).",
    )
    ap.add_argument(
        "--skip-cpu-tests",
        action="store_true",
        help="Skip standalone CPU unit tests during build.",
    )
    ap.add_argument(
        "--cpu-tests-only",
        action="store_true",
        help="Run standalone CPU unit tests without rebuilding CSP_BrushLab.dll.",
    )
    ap.add_argument("--gpu-tests", action="store_true", help="Build and run hardware D3D11/DComp GPU test suites.")
    ap.add_argument(
        "--update-tracked-shaders",
        action="store_true",
        help="Explicitly update tracked brushlab/VramDabShaderBytecode.gen.h in the source tree.",
    )
    args = ap.parse_args()

    out_dir = args.out_dir.resolve() if args.out_dir is not None else (cfg.OUT_ROOT / "brushlab")
    inv = load_and_verify_test_inventory()
    print(
        f"[brushlab] test inventory verified: {len(inv['test_files'])} *test*.cpp files classified "
        f"(cpu={sum(1 for e in inv['test_files'] if e['category'] == 'cpu_unit_suite')}, "
        f"gpu={sum(1 for e in inv['test_files'] if e['category'] == 'gpu_unit_suite')}, "
        f"helper={sum(1 for e in inv['test_files'] if e['category'] == 'helper_fixture')}, "
        f"host_or_capture={sum(1 for e in inv['test_files'] if e['category'] == 'host_pe_or_capture_required')}, "
        f"historical={sum(1 for e in inv['test_files'] if e['category'] == 'historical_archived')})",
        flush=True,
    )

    if not args.cpu_tests_only:
        build_dll(out_dir=out_dir, clean=args.clean, update_tracked_shaders=args.update_tracked_shaders)

    run_cpu = args.cpu_tests or args.cpu_tests_only or (not args.skip_cpu_tests)
    run_gpu = args.gpu_tests

    cpu_results: list[dict] = []
    gpu_results: list[dict] = []
    if run_cpu or run_gpu:
        gen_dir = ensure_precompiled_shaders(out_dir, force=False, update_tracked=False)
        vendor_objs, asm_objs = compile_minhook_and_asm(out_dir, out_dir / "obj", clean=False)
        if run_cpu:
            cpu_results = run_test_category(out_dir, inv, "cpu_unit_suite", gen_dir, vendor_objs, asm_objs)
        if run_gpu:
            gpu_results = run_test_category(out_dir, inv, "gpu_unit_suite", gen_dir, vendor_objs, asm_objs)
        report_path = write_test_results(out_dir, inv, cpu_results, gpu_results)
        print(
            f"[BRUSHLAB TEST SUMMARY] cpu={len(cpu_results)} PASS, gpu={len(gpu_results)} PASS | "
            f"report={report_path}",
            flush=True,
        )


if __name__ == "__main__":
    main()
