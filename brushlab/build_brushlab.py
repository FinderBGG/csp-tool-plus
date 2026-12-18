"""Portable clean-repository build & PE/ABI audit script for CSP_BrushLab.dll.

Builds CSP_BrushLab.dll exclusively from in-repo sources:
  - brushlab/
  - include/
  - third_party/minhook/

Never modifies live host installations or terminates running processes.
"""
from __future__ import annotations

import argparse
import ctypes
import hashlib
import os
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
OUT = cfg.OUT_ROOT / "brushlab"
OBJ = OUT / "obj"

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
        r = subprocess.run(["cmd", "/d", "/c", str(script)], cwd=str(cwd), env=env, stdout=f, stderr=subprocess.STDOUT, timeout=timeout)
    if r.returncode != 0:
        tail = log.read_text(encoding="utf-8", errors="replace")[-4000:]
        raise RuntimeError(f"VC step '{name}' failed ({r.returncode}):\n{tail}")


def ensure_precompiled_shaders(force: bool = False) -> None:
    tool = HERE / "tools" / "precompile_vram_shaders.py"
    shader_h = HERE / "VramDabShader.h"
    gen_h = HERE / "VramDabShaderBytecode.gen.h"
    if not tool.is_file() or not shader_h.is_file():
        return
    need = force or not gen_h.is_file() or max(shader_h.stat().st_mtime, tool.stat().st_mtime) > gen_h.stat().st_mtime
    if need:
        print("[dxbc] precompiling VramDabDevice HLSL compute shaders...", flush=True)
        subprocess.run([sys.executable, str(tool)], check=True)


def build_dll(clean: bool = False) -> Path:
    t0 = time.perf_counter()
    ensure_precompiled_shaders(force=clean)
    if clean and OUT.exists():
        shutil.rmtree(OUT)
    OBJ.mkdir(parents=True, exist_ok=True)

    inc_dirs = [HERE, INCLUDE_DIR, MINHOOK_DIR / "include", MINHOOK_DIR / "src" / "hde"]
    cfg.assert_clean_include_dirs(inc_dirs)

    # 1. MinHook C objects
    vendor_cmds, vendor_objs = [], []
    for rel in MINHOOK_FILES:
        src = MINHOOK_DIR / rel
        obj = OBJ / (Path(rel).stem + ".obj")
        vendor_objs.append(obj)
        if clean or not obj.exists() or src.stat().st_mtime > obj.stat().st_mtime:
            vendor_cmds.append([
                "cl", "/nologo", "/O2", "/MD", "/TC", "/c",
                "/D_WINDOWS", "/D_WIN32_WINNT=0x0A00",
                f"/I{MINHOOK_DIR / 'include'}", str(src), f"/Fo:{obj}",
            ])
    if vendor_cmds:
        run_vc(OUT, "vendor", vendor_cmds)

    # 2. x64 MASM thunks
    asm_src = HERE / "VramDab2DStub.asm"
    asm_objs = []
    if asm_src.is_file():
        asm_obj = OBJ / "VramDab2DStub.obj"
        asm_objs.append(asm_obj)
        if clean or not asm_obj.exists() or asm_src.stat().st_mtime > asm_obj.stat().st_mtime:
            run_vc(OUT, "asm", [["ml64", "/nologo", "/c", f"/Fo{asm_obj}", str(asm_src)]])

    # 3. Production C++ units
    active_units = [HERE / u for u in PROD_UNITS if (HERE / u).is_file()]
    prod_objs = [OBJ / (s.stem + ".obj") for s in active_units]
    flags = [
        "/nologo", "/utf-8", "/std:c++17", "/EHsc", "/MD", "/O2", "/W4", "/MP",
        "/D_WINDOWS", "/DUNICODE", "/D_UNICODE", "/DNOMINMAX", "/D_WIN32_WINNT=0x0A00",
        "/D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR=1",
        "/DBRUSHLAB_LAYER_PATH_SITES", "/DBRUSHLAB_DOCUMENT_REGISTRY_EXPERIMENT",
        "/DBRUSHLAB_DOCUMENT_ROUTE_EXPERIMENT", "/DBRUSHLAB_OPT_IN_MOVE_COST",
        "/DBRUSHLAB_TAB_DELIVERY_EXPERIMENT", "/DBRUSHLAB_ENABLE_DAB2D_ASM",
        f"/I{HERE}", f"/I{INCLUDE_DIR}", f"/I{REPO_ROOT / 'modules' / 'sai2_blend'}", f"/I{MINHOOK_DIR / 'include'}", f"/I{MINHOOK_DIR / 'src' / 'hde'}",
        f"/DBRUSHLAB_BUILD_ID={BUILD_ID}",
        f"/Fo:{OBJ}\\", "/c",
    ]
    print(f"[brushlab] compiling {len(active_units)} C++ units...", flush=True)
    run_vc(OUT, "compile", [["cl", *flags, *[str(s) for s in active_units]]])

    # 4. Version resource & link
    v0, v1, v2, v3 = VERSION_TUPLE
    rc_file = OUT / "BrushLab.rc"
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

    dll = OUT / "CSP_BrushLab.dll"
    run_vc(OUT, "link", [
        ["rc", "/nologo", "/fo", str(OUT / "BrushLab.res"), str(rc_file)],
        [
            "cl", "/nologo", "/MD", "/LD",
            *[str(o) for o in prod_objs], *[str(o) for o in vendor_objs], *[str(o) for o in asm_objs],
            str(OUT / "BrushLab.res"),
            f"/Fe:{dll}",
            "/link", "/INCREMENTAL:NO",
            "user32.lib", "gdi32.lib", "comctl32.lib", "bcrypt.lib", "version.lib",
            "d3d11.lib", "d3dcompiler.lib", "d2d1.lib", "dcomp.lib", "dxgi.lib",
        ],
    ])

    # 5. PE & ABI smoke audit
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

    assert sorted(exports) == [
        "CSPBrushLab_ApplyOptimizationSettingsV1",
        "CSPBrushLab_OpenPanelV1",
        "CSPBrushLab_QueryOptimizationStateV1",
        "TriglavPluginCall",
    ], f"Unexpected exports: {exports}"
    assert not any("cspmod" in n or "csppluscore" in n for n in imports), f"Unexpected direct core import: {imports}"
    assert "VirtualProtectEx" in k32_syms and "OpenProcess" in k32_syms, "Missing VirtualProtectEx/OpenProcess"
    if "_Mtx_lock" in msvcp_syms:
        assert "_Mtx_init_in_situ" in msvcp_syms, "Missing _Mtx_init_in_situ (UDM CRT gate)"

    # Unknown-host Triglav ABI smoke check
    loaded = ctypes.WinDLL(str(dll), use_last_error=True)
    entry = loaded.TriglavPluginCall
    entry.argtypes = [ctypes.POINTER(ctypes.c_long), ctypes.POINTER(ctypes.c_void_p), ctypes.c_long, ctypes.c_void_p, ctypes.c_void_p]
    entry.restype = None
    result, context, server = ctypes.c_long(123), ctypes.c_void_p(), ctypes.create_string_buffer(4104)
    entry(ctypes.byref(result), ctypes.byref(context), 0x101, server, None)
    assert result.value == -1 and not context.value, "Malformed server not refused"
    mod_rec = (ctypes.c_uint64 * 4)(1, 2, 3, 0)
    host_obj = ctypes.c_uint64(0x1234)
    ctypes.memmove(ctypes.addressof(server) + 0x0000, ctypes.byref(ctypes.c_uint64(ctypes.addressof(mod_rec))), 8)
    ctypes.memmove(ctypes.addressof(server) + 0x1000, ctypes.byref(ctypes.c_uint64(ctypes.addressof(host_obj))), 8)
    result.value = 123
    entry(ctypes.byref(result), ctypes.byref(context), 0x101, server, None)
    assert result.value == 0 and not context.value, "Unsupported Triglav host must silently succeed with null context"

    dt = time.perf_counter() - t0
    print(f"[BRUSHLAB BUILD OK] {dll} | {dll.stat().st_size:,} B | sha256={sha256(dll)} | {dt:.1f}s")
    return dll


def build_and_run_gpu_tests() -> None:
    gpu_dir = OUT / "gpu-tests"
    gpu_dir.mkdir(parents=True, exist_ok=True)
    common_flags = [
        "/nologo", "/utf-8", "/std:c++17", "/EHsc", "/MD", "/O2", "/W3",
        "/D_WINDOWS", "/DUNICODE", "/D_UNICODE", "/DNOMINMAX", "/D_WIN32_WINNT=0x0A00",
        "/D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR=1",
        f"/I{HERE}", f"/I{INCLUDE_DIR}", f"/I{REPO_ROOT / 'modules' / 'sai2_blend'}", f"/I{MINHOOK_DIR / 'include'}", f"/I{MINHOOK_DIR / 'src' / 'hde'}",
    ]
    sai2_exe = gpu_dir / "test_sai2_gpu_hlsl.exe"
    sai2_src = HERE / "tests" / "test_sai2_gpu_hlsl.cpp"
    if sai2_src.is_file():
        run_vc(gpu_dir, "build_sai2_hlsl", [[
            "cl", *common_flags, str(sai2_src),
            f"/Fo:{gpu_dir / 'sai2_hlsl.obj'}", f"/Fe:{sai2_exe}",
            "/link", "/INCREMENTAL:NO", "d3d11.lib", "d3dcompiler.lib", "dxgi.lib",
        ]])
        r = subprocess.run([str(sai2_exe)], cwd=str(gpu_dir), capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=180)
        if r.returncode != 0:
            raise RuntimeError(f"test_sai2_gpu_hlsl failed:\n{r.stdout}\n{r.stderr}")
        print(f"[BRUSHLAB GPU TEST OK] {(r.stdout.strip().splitlines() or ['PASS'])[-1]}")


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--clean", action="store_true")
    ap.add_argument("--gpu-tests", action="store_true")
    args = ap.parse_args()
    build_dll(clean=args.clean)
    if args.gpu_tests:
        build_and_run_gpu_tests()


if __name__ == "__main__":
    main()
