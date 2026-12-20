"""Build, PE-audit, and test AA_CSPPlusLoader.dll (portable clean-repo build).

Enforces B04 (no Python assert for release checks), B03 (no /DNDEBUG on tests),
B08 (single version source), R01 (strict V2 commit/status handshake), and S03
(canonical host-dir path verification).
"""
from __future__ import annotations

import argparse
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
#include <string.h>
#include "CspPlusExports.h"

static int gInitRet = 1;
static int gCommitRet = 1;
static uint32_t gCommitPhase = CSPPLUS_INIT_PHASE_READY;
static uint32_t gCommitFlags = CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS;
static uint32_t gAbiVersion = CSPPLUS_INIT_STATUS_ABI_V1;
static uint32_t gStructSize = (uint32_t)sizeof(CspPlusInitStatusV1);
static uint32_t gReqTotal = 1u;
static uint32_t gReqOk = 1u;
static uint32_t gOptTotal = 1u;
static uint32_t gOptOk = 1u;
static char gReason[64] = "initialization_complete";
static int gInitCount = 0;
static int gCommitCount = 0;
static int gAbortCount = 0;

__declspec(dllexport) void __cdecl MockCore_Configure(
    int initRet, int commitRet, uint32_t phase, uint32_t flags, const char* reason)
{
    gInitRet = initRet;
    gCommitRet = commitRet;
    gCommitPhase = phase;
    gCommitFlags = flags;
    gAbiVersion = CSPPLUS_INIT_STATUS_ABI_V1;
    gStructSize = (uint32_t)sizeof(CspPlusInitStatusV1);
    gReqTotal = 1u;
    gReqOk = (initRet && commitRet) ? 1u : 0u;
    gOptTotal = 1u;
    gOptOk = (phase == CSPPLUS_INIT_PHASE_READY) ? 1u : 0u;
    memset(gReason, 0, sizeof(gReason));
    if (reason) {
        strncpy_s(gReason, sizeof(gReason), reason, _TRUNCATE);
    }
    gInitCount = 0;
    gCommitCount = 0;
    gAbortCount = 0;
}

__declspec(dllexport) void __cdecl MockCore_ConfigureRaw(
    int initRet, int commitRet, uint32_t abiVersion, uint32_t structSize,
    uint32_t phase, uint32_t flags, uint32_t reqTotal, uint32_t reqOk,
    uint32_t optTotal, uint32_t optOk, const char* reason)
{
    MockCore_Configure(initRet, commitRet, phase, flags, reason);
    gAbiVersion = abiVersion;
    gStructSize = structSize;
    gReqTotal = reqTotal;
    gReqOk = reqOk;
    gOptTotal = optTotal;
    gOptOk = optOk;
}

__declspec(dllexport) void __cdecl MockCore_SetInitReturn(int v) {
    MockCore_Configure(
        v, 1,
        v ? CSPPLUS_INIT_PHASE_READY : CSPPLUS_INIT_PHASE_FAILED,
        CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS,
        v ? "initialization_complete" : "core_initialize_failed");
}

__declspec(dllexport) void __cdecl MockCore_GetCounts(int* i, int* c, int* a) {
    if (i) *i = gInitCount;
    if (c) *c = gCommitCount;
    if (a) *a = gAbortCount;
}

static void FillStatus(CspPlusInitStatusV1* out) {
    if (!out || out->structSize < (uint32_t)sizeof(CspPlusInitStatusV1)) return;
    out->structSize = gStructSize;
    out->abiVersion = gAbiVersion;
    out->phase = gCommitPhase;
    out->flags = gCommitFlags;
    out->requiredTotal = gReqTotal;
    out->requiredSucceeded = gReqOk;
    out->optionalTotal = gOptTotal;
    out->optionalSucceeded = gOptOk;
    memset(out->reason, 0, sizeof(out->reason));
    strncpy_s(out->reason, sizeof(out->reason), gReason, _TRUNCATE);
}

CSPPLUS_EXPORT bool CSPPlus_Initialize(void) {
    ++gInitCount;
    return gInitRet != 0;
}

CSPPLUS_EXPORT void CSPPlus_CommitInitialization(void) {
    CspPlusInitStatusV1 st;
    memset(&st, 0, sizeof(st));
    st.structSize = (uint32_t)sizeof(st);
    (void)CSPPlus_CommitInitializationV2(&st);
}

CSPPLUS_EXPORT bool CSPPlus_CommitInitializationV2(CspPlusInitStatusV1* outStatus) {
    ++gCommitCount;
    FillStatus(outStatus);
    return gCommitRet != 0;
}

CSPPLUS_EXPORT bool CSPPlus_GetInitStatusV1(CspPlusInitStatusV1* outStatus) {
    if (!outStatus || outStatus->structSize < (uint32_t)sizeof(CspPlusInitStatusV1)) return false;
    FillStatus(outStatus);
    return true;
}

CSPPLUS_EXPORT void CSPPlus_AbortInitialization(void) {
    ++gAbortCount;
}

BOOL WINAPI DllMain(HINSTANCE m, DWORD r, LPVOID p) {
    (void)m; (void)r; (void)p;
    return TRUE;
}
"""

MISSING_EXPORTS_CORE_C = r"""
#include <windows.h>
#include "CspPlusExports.h"

/* Intentionally exports ONLY legacy Initialize/Abort (missing V2 commit/status exports). */
CSPPLUS_EXPORT bool CSPPlus_Initialize(void) { return true; }
CSPPLUS_EXPORT void CSPPlus_AbortInitialization(void) { }

BOOL WINAPI DllMain(HINSTANCE m, DWORD r, LPVOID p) {
    (void)m; (void)r; (void)p;
    return TRUE;
}
"""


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


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--version", default=None, help="Product version tag (defaults to repo VERSION)")
    args = ap.parse_args()
    version = cfg.read_repo_version() if args.version is None else args.version.strip()
    cfg.validate_version_tag(version)
    ver_flag = cfg.product_version_define_flag(version)

    OBJ_DIR.mkdir(parents=True, exist_ok=True)
    wrong_dir = OBJ_DIR / "wrong_dir"
    missing_dir = OBJ_DIR / "missing_exports"
    wrong_dir.mkdir(parents=True, exist_ok=True)
    missing_dir.mkdir(parents=True, exist_ok=True)

    inc_flags = " ".join(cfg.assert_clean_include_dirs([INCLUDE_DIR]))

    c_prod_flags = (
        "/nologo /utf-8 /TC /std:c11 /O2 /MD /W4 /WX /DNDEBUG "
        "/DUNICODE /D_UNICODE /D_WINDOWS /DWIN32_LEAN_AND_MEAN "
        f"/D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR=1 {ver_flag} {inc_flags}"
    )
    cpp_test_flags = (
        "/nologo /utf-8 /std:c++20 /O2 /MD /EHsc /W4 /WX /UNDEBUG "
        "/DUNICODE /D_UNICODE /D_WINDOWS /DWIN32_LEAN_AND_MEAN /DNOMINMAX "
        f"/D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR=1 {ver_flag} {inc_flags}"
    )

    mock_c = OBJ_DIR / "mock_core.c"
    missing_c = missing_dir / "missing_exports_core.c"
    mock_dll = OBJ_DIR / "CSPPlusCore.dll"
    wrong_dir_dll = wrong_dir / "CSPPlusCore.dll"
    # Place missing_exports test runner in missing_dir so its <HostDir>\CSPPlusCore.dll matches!
    missing_dll = missing_dir / "CSPPlusCore.dll"
    mock_c.write_text(MOCK_CORE_C, encoding="utf-8")
    missing_c.write_text(MISSING_EXPORTS_CORE_C, encoding="utf-8")

    smoke_exe = OBJ_DIR / "loader_smoke_tests.exe"
    r01_exe = OBJ_DIR / "loader_r01_s03_tests.exe"
    # Note: Case 2 loads missing_dll from missing_dir? Wait: to test same-dir missing exports,
    # we run a tiny copy of missing_dll placed at same dir OR swap during test!
    # Simpler: copy r01_exe into OBJ_DIR and also test missing_exports in missing_dir, OR pass a separate
    # helper; wait — in loader_r01_s03_tests.cpp Case 2 loads missingExportsPath from missing_dir while
    # the exe is in OBJ_DIR, which would trigger S03 core_path_mismatch BEFORE R01 missing exports!
    # Let's compile a tiny second invocation or copy r01_exe cleanly! Wait: let's place missing_dll check
    # via dedicated mode arg `--case missing-exports` run from `missing_dir`!

    cmds = [
        "@echo off",
        f'call "{cfg.find_vcvars64()}" >nul',
        f'cl {c_prod_flags} /c /Fo"{OBJ_DIR / "AA_CSPPlusLoader.obj"}" "{LOADER_DIR / "AA_CSPPlusLoader.c"}"',
        "if errorlevel 1 exit /b 1",
        f'link /nologo /DLL /INCREMENTAL:NO /OUT:"{DLL_OUT}" "{OBJ_DIR / "AA_CSPPlusLoader.obj"}" kernel32.lib',
        "if errorlevel 1 exit /b 1",
        f'cl {c_prod_flags} /DCSPPLUS_CORE_EXPORTS /LD "{mock_c}" /Fe:"{mock_dll}" /Fo"{OBJ_DIR / "mock_core.obj"}" /link /INCREMENTAL:NO kernel32.lib',
        "if errorlevel 1 exit /b 1",
        f'copy /Y "{mock_dll}" "{wrong_dir_dll}" >nul',
        "if errorlevel 1 exit /b 1",
        f'cl {c_prod_flags} /DCSPPLUS_CORE_EXPORTS /LD "{missing_c}" /Fe:"{missing_dll}" /Fo"{missing_dir / "missing_core.obj"}" /link /INCREMENTAL:NO kernel32.lib',
        "if errorlevel 1 exit /b 1",
        f'cl {cpp_test_flags} "{TESTS_DIR / "loader_smoke_tests.cpp"}" /Fe:"{smoke_exe}" /Fo"{OBJ_DIR / "loader_smoke_tests.obj"}" /link /INCREMENTAL:NO kernel32.lib',
        "if errorlevel 1 exit /b 1",
        f'cl {cpp_test_flags} "{LOADER_DIR / "loader_r01_s03_tests.cpp"}" /Fe:"{r01_exe}" /Fo"{OBJ_DIR / "loader_r01_s03_tests.obj"}" /link /INCREMENTAL:NO kernel32.lib',
        "if errorlevel 1 exit /b 1",
        f'copy /Y "{r01_exe}" "{missing_dir / "loader_r01_s03_tests.exe"}" >nul',
        "if errorlevel 1 exit /b 1",
        f'"{smoke_exe}" "{DLL_OUT}" "{mock_dll}"',
        "if errorlevel 1 exit /b 1",
        f'"{r01_exe}" --main "{DLL_OUT}" "{mock_dll}" "{wrong_dir_dll}"',
        "if errorlevel 1 exit /b 1",
        f'"{missing_dir / "loader_r01_s03_tests.exe"}" --missing-exports "{DLL_OUT}" "{missing_dll}"',
        "if errorlevel 1 exit /b 1",
    ]
    run_batch(OBJ_DIR / "build_loader.cmd", cmds, OUT_DIR)

    size = DLL_OUT.stat().st_size
    require(size < 64 * 1024, f"AA_CSPPlusLoader.dll exceeds 64 KB budget: {size} B")

    pe = pefile.PE(str(DLL_OUT))
    exports = [e.name.decode("ascii", errors="replace") for e in pe.DIRECTORY_ENTRY_EXPORT.symbols if e.name]
    forwarders = [e.forwarder for e in pe.DIRECTORY_ENTRY_EXPORT.symbols if e.forwarder]
    require(exports == ["TriglavPluginCall"], f"Unexpected exports: {exports}")
    require(not forwarders, f"Forbidden forwarders: {forwarders}")

    imports = {entry.dll.decode("ascii", errors="replace").lower() for entry in pe.DIRECTORY_ENTRY_IMPORT}
    pe.close()
    for forbidden in ("csppluscore.dll", "cspmod.dll", "cspmodvp.dll", "msvcp140.dll", "sdl3.dll"):
        require(forbidden not in imports, f"Forbidden static import in loader: {forbidden}")

    sha256 = hashlib.sha256(DLL_OUT.read_bytes()).hexdigest()
    print(
        f"[LOADER AUDIT OK] {DLL_OUT} | version={version} | {size:,} B ({size / 1024:.1f} KB) | "
        f"exports={exports} | imports={sorted(imports)} | sha256={sha256}"
    )


if __name__ == "__main__":
    main()
