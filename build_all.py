"""Single-command end-to-end clean build, audit, and installer packaging for CSP Tool PLUS.

Usage:
  python build_all.py [--version 26w51c] [--skip-gpu-tests]
"""
from __future__ import annotations

import argparse
import pathlib
import subprocess
import sys
import time

sys.stdout.reconfigure(encoding="utf-8")

REPO_ROOT = pathlib.Path(__file__).resolve().parent


def run_step(title: str, cmd: list[str]) -> None:
    print(f"\n==================== {title} ====================", flush=True)
    t0 = time.perf_counter()
    r = subprocess.run(cmd, cwd=str(REPO_ROOT))
    if r.returncode != 0:
        raise SystemExit(f"[FAILED] {title} exited with code {r.returncode}")
    print(f"[DONE] {title} ({time.perf_counter() - t0:.1f}s)", flush=True)


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--version", default="26w51c", help="Release version tag in YYwWWa format (e.g. 26w51c)")
    ap.add_argument("--skip-gpu-tests", action="store_true", help="Skip GPU execution tests (for headless CI runners)")
    args = ap.parse_args()

    py = sys.executable
    t_total = time.perf_counter()

    # 1. Minimal pure-C11 host bootstrap loader (AA_CSPPlusLoader.dll)
    run_step("1/7 Loader (AA_CSPPlusLoader.dll)", [py, str(REPO_ROOT / "loader" / "build_loader.py")])

    # 2. All 31 SmoothFilter_* plugins + SmoothFilter_NativePasses.dll
    filt_cmd = [py, str(REPO_ROOT / "filters" / "build_clean_filters.py")]
    if args.skip_gpu_tests:
        filt_cmd.append("--skip-gpu-tests")
    run_step("2/7 Clean Filters (31 SmoothFilter_* + NativePasses)", filt_cmd)

    # 3. BrushLab engine (CSP_BrushLab.dll)
    bl_cmd = [py, str(REPO_ROOT / "brushlab" / "build_brushlab.py")]
    if not args.skip_gpu_tests:
        bl_cmd.append("--gpu-tests")
    run_step("3/7 BrushLab Engine (CSP_BrushLab.dll)", bl_cmd)

    # 4. Unified CSPPlusCore.dll (Core + UI + VHSV + Sai2Blend + Feature Modules)
    run_step("4/7 Unified Core (CSPPlusCore.dll)", [py, str(REPO_ROOT / "build" / "build_cspplus_core.py")])

    # 5. Core/UI/VHSV unit test suite (19 tests)
    run_step("5/7 Core & UI Unit Tests (19 suites)", [py, str(REPO_ROOT / "core" / "build_clean_core_base.py"), "--tests-only"])

    # 6. Automated 5-Gate Zero-Upstream Audit
    audit_cmd = [py, str(REPO_ROOT / "build" / "audit_zero_upstream.py")]
    if args.skip_gpu_tests:
        audit_cmd.append("--skip-gpu-tests")
    run_step("6/7 Zero-Upstream 5-Gate Audit", audit_cmd)

    # 7. Unified Multi-DPI Installer (Setup.exe + 12 installer tests)
    run_step(
        f"7/7 Unified Installer ({args.version})",
        [py, str(REPO_ROOT / "installer" / "build_unified.py"), "--version", args.version],
    )

    print(f"\n[BUILD_ALL SUCCESS] Full clean build, 5/5 gates, and installer finished in {time.perf_counter() - t_total:.1f}s.")


if __name__ == "__main__":
    main()
