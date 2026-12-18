"""Build, PE-audit, and smoke-test AA_CSPPlusLoader.dll (portable clean-repo build)."""
from __future__ import annotations

import hashlib
import pathlib
import subprocess
import sys

sys.stdout.reconfigure(encoding="utf-8")

LOADER_DIR = pathlib.Path(__file__).resolve().parent
REPO_ROOT = LOADER_DIR.parent
INCLUDE_DIR = REPO_ROOT / "include"
TESTS_DIR = REPO_ROOT / "tests"

sys.path.insert(0, str(REPO_ROOT / "build"))
import common_build_config as cfg
import pefile

OUT_DIR = cfg.OUT_ROOT / "loader"
OBJ_DIR = OUT_DIR / "obj"
DLL_OUT = OUT_DIR / "AA_CSPPlusLoader.dll"

MOCK_CORE_C = r"""
#include <windows.h>
#include "CspPlusExports.h"

static int gInitRet = 1;
static int gInitCount = 0;
static int gCommitCount = 0;
static int gAbortCount = 0;

__declspec(dllexport) void __cdecl MockCore_SetInitReturn(int v) {
    gInitRet = v;
    gInitCount = 0;
    gCommitCount = 0;
    gAbortCount = 0;
}

__declspec(dllexport) void __cdecl MockCore_GetCounts(int* i, int* c, int* a) {
    if (i) *i = gInitCount;
    if (c) *c = gCommitCount;
    if (a) *a = gAbortCount;
}

CSPPLUS_EXPORT bool CSPPlus_Initialize(void) {
    ++gInitCount;
    return gInitRet != 0;
}

CSPPLUS_EXPORT void CSPPlus_CommitInitialization(void) {
    ++gCommitCount;
}

CSPPLUS_EXPORT void CSPPlus_AbortInitialization(void) {
    ++gAbortCount;
}

BOOL WINAPI DllMain(HINSTANCE m, DWORD r, LPVOID p) {
    (void)m; (void)r; (void)p;
    return TRUE;
}
"""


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


def main() -> None:
    OBJ_DIR.mkdir(parents=True, exist_ok=True)
    inc_flags = " ".join(cfg.assert_clean_include_dirs([INCLUDE_DIR]))

    c_flags = (
        "/nologo /utf-8 /TC /std:c11 /O2 /MD /W4 /WX /DNDEBUG "
        "/DUNICODE /D_UNICODE /D_WINDOWS /DWIN32_LEAN_AND_MEAN "
        f"/D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR=1 {inc_flags}"
    )
    cpp_flags = (
        "/nologo /utf-8 /std:c++20 /O2 /MD /EHsc /W4 /WX /DNDEBUG "
        "/DUNICODE /D_UNICODE /D_WINDOWS /DWIN32_LEAN_AND_MEAN /DNOMINMAX "
        f"/D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR=1 {inc_flags}"
    )

    mock_c = OBJ_DIR / "mock_core.c"
    mock_dll = OBJ_DIR / "CSPPlusCore.dll"
    mock_c.write_text(MOCK_CORE_C, encoding="utf-8")
    smoke_exe = OBJ_DIR / "loader_smoke_tests.exe"

    cmds = [
        "@echo off",
        f'call "{cfg.find_vcvars64()}" >nul',
        f'cl {c_flags} /c /Fo"{OBJ_DIR / "AA_CSPPlusLoader.obj"}" "{LOADER_DIR / "AA_CSPPlusLoader.c"}"',
        "if errorlevel 1 exit /b 1",
        f'link /nologo /DLL /INCREMENTAL:NO /OUT:"{DLL_OUT}" "{OBJ_DIR / "AA_CSPPlusLoader.obj"}" kernel32.lib',
        "if errorlevel 1 exit /b 1",
        f'cl {c_flags} /DCSPPLUS_CORE_EXPORTS /LD "{mock_c}" /Fe:"{mock_dll}" /Fo"{OBJ_DIR / "mock_core.obj"}" /link /INCREMENTAL:NO kernel32.lib',
        "if errorlevel 1 exit /b 1",
        f'cl {cpp_flags} "{TESTS_DIR / "loader_smoke_tests.cpp"}" /Fe:"{smoke_exe}" /Fo"{OBJ_DIR / "loader_smoke_tests.obj"}" /link /INCREMENTAL:NO kernel32.lib',
        "if errorlevel 1 exit /b 1",
        f'"{smoke_exe}" "{DLL_OUT}" "{mock_dll}"',
        "if errorlevel 1 exit /b 1",
    ]
    run_batch(OBJ_DIR / "build_loader.cmd", cmds, OUT_DIR)

    size = DLL_OUT.stat().st_size
    assert size < 64 * 1024, f"AA_CSPPlusLoader.dll exceeds 64 KB budget: {size} B"

    pe = pefile.PE(str(DLL_OUT))
    exports = [e.name.decode("ascii", errors="replace") for e in pe.DIRECTORY_ENTRY_EXPORT.symbols if e.name]
    forwarders = [e.forwarder for e in pe.DIRECTORY_ENTRY_EXPORT.symbols if e.forwarder]
    assert exports == ["TriglavPluginCall"], f"Unexpected exports: {exports}"
    assert not forwarders, f"Forbidden forwarders: {forwarders}"

    imports = {entry.dll.decode("ascii", errors="replace").lower() for entry in pe.DIRECTORY_ENTRY_IMPORT}
    pe.close()
    for forbidden in ("csppluscore.dll", "cspmod.dll", "cspmodvp.dll", "msvcp140.dll", "sdl3.dll"):
        assert forbidden not in imports, f"Forbidden static import in loader: {forbidden}"

    sha256 = hashlib.sha256(DLL_OUT.read_bytes()).hexdigest()
    print(
        f"[LOADER AUDIT OK] {DLL_OUT} | {size:,} B ({size / 1024:.1f} KB) | "
        f"exports={exports} | imports={sorted(imports)} | sha256={sha256}"
    )


if __name__ == "__main__":
    main()
