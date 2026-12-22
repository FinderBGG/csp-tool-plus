"""Single-command end-to-end clean build, audit, and installer packaging for CSP Tool PLUS.

Hardened for B01 (fail-fast profile preflight), B04 (no Python assert),
B05 (authoritative end-to-end report written IMMEDIATELY on entry including invalid CLI/version
errors, with unique build_id, git dirty state, source inventory digest, progressive per-suite
statuses, and zero stale report reuse), and B08 (single version source from repo VERSION file).

Usage:
  python -O build_all.py [--version 1.0.0] [--skip-gpu-tests]
"""
from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import pathlib
import platform
import subprocess
import sys
import time
import uuid

sys.stdout.reconfigure(encoding="utf-8")

REPO_ROOT = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(REPO_ROOT / "build"))
import common_build_config as cfg


class NonExitingArgumentParser(argparse.ArgumentParser):
    def error(self, message: str) -> None:
        raise ValueError(f"Invalid CLI arguments: {message}")


def get_git_state() -> dict:
    state = {"commit": "unknown", "dirty": None, "modified_count": 0, "untracked_count": 0}
    try:
        r = subprocess.run(["git", "rev-parse", "HEAD"], cwd=str(REPO_ROOT), capture_output=True, text=True, timeout=10)
        if r.returncode == 0:
            state["commit"] = r.stdout.strip()
        s = subprocess.run(["git", "status", "--porcelain"], cwd=str(REPO_ROOT), capture_output=True, text=True, timeout=10)
        if s.returncode == 0:
            lines = [ln for ln in s.stdout.splitlines() if ln.strip()]
            untracked = sum(1 for ln in lines if ln.startswith("??"))
            modified = len(lines) - untracked
            state["dirty"] = len(lines) > 0
            state["modified_count"] = modified
            state["untracked_count"] = untracked
    except Exception:
        pass
    return state


def compute_source_tree_digest() -> tuple[str, int]:
    """Compact deterministic SHA-256 over all non-out source file paths + contents."""
    h = hashlib.sha256()
    count = 0
    entries: list[pathlib.Path] = []
    for p in REPO_ROOT.rglob("*"):
        if not p.is_file():
            continue
        rel = p.relative_to(REPO_ROOT)
        parts_lower = [part.lower() for part in rel.parts]
        if any(part in ("out", "obj", "__pycache__", ".git") or part.startswith("out-") for part in parts_lower):
            continue
        entries.append(p)
    entries.sort(key=lambda x: x.relative_to(REPO_ROOT).as_posix().lower())
    for p in entries:
        rel_str = p.relative_to(REPO_ROOT).as_posix()
        fh = hashlib.sha256()
        with p.open("rb") as f:
            for chunk in iter(lambda: f.read(1 << 20), b""):
                fh.update(chunk)
        h.update(f"{rel_str}:{fh.hexdigest()}\n".encode("utf-8"))
        count += 1
    return h.hexdigest(), count


def sha256_if_exists(path: pathlib.Path) -> str | None:
    if not path.is_file():
        return None
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def write_report(report_path: pathlib.Path, report: dict) -> None:
    tmp = report_path.with_suffix(".json.tmp")
    text = json.dumps(report, indent=2, ensure_ascii=False) + "\n"
    tmp.write_text(text, encoding="utf-8")
    tmp.replace(report_path)


def run_step(step_record: dict, cmd: list[str]) -> None:
    title = step_record["title"]
    print(f"\n==================== {title} ====================", flush=True)
    t0 = time.perf_counter()
    step_record["status"] = "RUNNING"
    r = subprocess.run(cmd, cwd=str(REPO_ROOT))
    step_record["duration_sec"] = round(time.perf_counter() - t0, 2)
    step_record["exit_code"] = r.returncode
    if r.returncode != 0:
        step_record["status"] = "FAIL"
        raise RuntimeError(f"[FAILED] {title} exited with code {r.returncode}")
    step_record["status"] = "PASS"
    print(f"[DONE] {title} ({step_record['duration_sec']:.1f}s)", flush=True)


def main() -> None:
    t_total = time.perf_counter()
    cfg.OUT_ROOT.mkdir(parents=True, exist_ok=True)
    report_path = cfg.OUT_ROOT / "build_all_report.json"

    git_state = get_git_state()
    src_digest, src_files = compute_source_tree_digest()
    build_id = f"build-{datetime.datetime.now(datetime.timezone.utc).strftime('%Y%m%dT%H%M%SZ')}-{uuid.uuid4().hex[:8]}"

    # B05: Immediately create a fresh failure-state report BEFORE parsing CLI args or validating version,
    # guaranteeing no stale overall_passed=true report can ever survive an early error.
    report: dict = {
        "schema": 3,
        "build_id": build_id,
        "overall_passed": False,
        "started_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "finished_utc": None,
        "git_commit": git_state["commit"],
        "git_dirty": git_state["dirty"],
        "git_modified_count": git_state["modified_count"],
        "git_untracked_count": git_state["untracked_count"],
        "source_tree_sha256": src_digest,
        "source_files_count": src_files,
        "cli_args": sys.argv[1:],
        "version": None,
        "python_version": sys.version.split()[0],
        "python_optimize_flag": sys.flags.optimize,
        "os": platform.platform(),
        "gpu_tests_status": "NOT_RUN",
        "suites_status": {
            "profiles": "NOT_RUN",
            "loader": "NOT_RUN",
            "filters_gpu": "NOT_RUN",
            "brushlab_cpu": "NOT_RUN",
            "brushlab_gpu": "NOT_RUN",
            "core_tests": "NOT_RUN",
            "pre_package_audit": "NOT_RUN",
            "installer_tests": "NOT_RUN",
        },
        "steps": [
            {"title": "Pre-flight Argument & Version Validation", "status": "RUNNING", "exit_code": None, "duration_sec": 0.0}
        ],
        "artifacts": {},
        "error": None,
    }
    write_report(report_path, report)

    try:
        ap = NonExitingArgumentParser()
        ap.add_argument("--version", default=None, help="Release version in SemVer MAJOR.MINOR.PATCH format (defaults to VERSION file)")
        ap.add_argument("--skip-gpu-tests", action="store_true", help="Skip GPU execution tests (for headless CI runners)")
        args = ap.parse_args()

        version = cfg.read_repo_version() if args.version is None else args.version.strip()
        report["version"] = version
        cfg.validate_version_tag(version)

        py_cmd = [sys.executable, "-O"] if sys.flags.optimize else [sys.executable]
        step_defs = [
            ("0/7 Profile Preflight (Canonical LF & SHA-256)", py_cmd + [str(REPO_ROOT / "build" / "check_profiles.py")]),
            ("1/7 Loader (AA_CSPPlusLoader.dll)", py_cmd + [str(REPO_ROOT / "loader" / "build_loader.py"), "--version", version]),
            (
                "2/7 Clean Filters (31 SmoothFilter_* + NativePasses)",
                py_cmd + [str(REPO_ROOT / "filters" / "build_clean_filters.py")]
                + (["--skip-gpu-tests"] if args.skip_gpu_tests else []),
            ),
            (
                "3/7 BrushLab Engine (CSP_BrushLab.dll)",
                py_cmd + [str(REPO_ROOT / "brushlab" / "build_brushlab.py")]
                + ([] if args.skip_gpu_tests else ["--gpu-tests"]),
            ),
            ("4/7 Unified Core (CSPPlusCore.dll)", py_cmd + [str(REPO_ROOT / "build" / "build_cspplus_core.py"), "--version", version]),
            ("5/7 Core & UI Unit Tests", py_cmd + [str(REPO_ROOT / "core" / "build_clean_core_base.py"), "--tests-only"]),
            (
                "6/7 Pre-Package Zero-Upstream Audit",
                py_cmd + [str(REPO_ROOT / "build" / "audit_zero_upstream.py")]
                + (["--skip-gpu-tests"] if args.skip_gpu_tests else []),
            ),
            (
                f"7/7 Unified Installer & Tests ({version})",
                py_cmd + [str(REPO_ROOT / "installer" / "build_unified.py"), "--version", version],
            ),
        ]

        steps_report = [
            {"title": title, "status": "NOT_RUN", "exit_code": None, "duration_sec": 0.0}
            for title, _ in step_defs
        ]
        report["steps"] = steps_report
        report["gpu_tests_status"] = "SKIPPED" if args.skip_gpu_tests else "NOT_RUN"
        if args.skip_gpu_tests:
            report["suites_status"]["filters_gpu"] = "SKIPPED"
            report["suites_status"]["brushlab_gpu"] = "SKIPPED"
        write_report(report_path, report)

        for idx, (_, cmd) in enumerate(step_defs):
            try:
                run_step(steps_report[idx], cmd)
            except Exception:
                if idx == 0:
                    report["suites_status"]["profiles"] = "FAIL"
                elif idx == 1:
                    report["suites_status"]["loader"] = "FAIL"
                elif idx == 2 and not args.skip_gpu_tests:
                    report["suites_status"]["filters_gpu"] = "FAIL"
                    report["gpu_tests_status"] = "FAIL"
                elif idx == 3:
                    report["suites_status"]["brushlab_cpu"] = "FAIL"
                    if not args.skip_gpu_tests:
                        report["suites_status"]["brushlab_gpu"] = "FAIL"
                        report["gpu_tests_status"] = "FAIL"
                elif idx == 5:
                    report["suites_status"]["core_tests"] = "FAIL"
                elif idx == 6:
                    report["suites_status"]["pre_package_audit"] = "FAIL"
                elif idx == 7:
                    report["suites_status"]["installer_tests"] = "FAIL"
                raise

            if idx == 0:
                report["suites_status"]["profiles"] = "PASS"
            elif idx == 1:
                report["suites_status"]["loader"] = "PASS"
            elif idx == 2:
                if not args.skip_gpu_tests:
                    report["suites_status"]["filters_gpu"] = "PASS"
                for obj_f in (cfg.OUT_ROOT / "filters" / "obj").rglob("*.obj"):
                    obj_f.unlink(missing_ok=True)
            elif idx == 3:
                report["suites_status"]["brushlab_cpu"] = "PASS"
                if not args.skip_gpu_tests:
                    report["suites_status"]["brushlab_gpu"] = "PASS"
                for obj_f in (cfg.OUT_ROOT / "brushlab").rglob("*.obj"):
                    obj_f.unlink(missing_ok=True)
            elif idx == 4:
                for obj_f in (cfg.OUT_ROOT / "core" / "obj").rglob("*.obj"):
                    obj_f.unlink(missing_ok=True)
            elif idx == 5:
                report["suites_status"]["core_tests"] = "PASS"
                for obj_f in (cfg.OUT_ROOT / "core-base").rglob("*.obj"):
                    obj_f.unlink(missing_ok=True)
            elif idx == 6:
                report["suites_status"]["pre_package_audit"] = "PASS"
                if not args.skip_gpu_tests:
                    report["gpu_tests_status"] = "PASS"
            elif idx == 7:
                report["suites_status"]["installer_tests"] = "PASS"
            write_report(report_path, report)

        installer_exe = cfg.OUT_ROOT / "release" / f"CSP Tool PLUS-{version}-Setup.exe"
        if not installer_exe.is_file():
            raise RuntimeError(f"Expected installer missing after Step 7: {installer_exe}")
        latest_json = cfg.OUT_ROOT / "release" / "latest.json"
        if not latest_json.is_file():
            raise RuntimeError(f"Expected update feed missing after Step 7: {latest_json}")

        report["artifacts"] = {
            "loader_sha256": sha256_if_exists(cfg.OUT_ROOT / "loader" / "AA_CSPPlusLoader.dll"),
            "core_sha256": sha256_if_exists(cfg.OUT_ROOT / "core" / "CSPPlusCore.dll"),
            "brushlab_sha256": sha256_if_exists(cfg.OUT_ROOT / "brushlab" / "CSP_BrushLab.dll"),
            "installer_name": installer_exe.name,
            "installer_bytes": installer_exe.stat().st_size,
            "installer_sha256": sha256_if_exists(installer_exe),
            "latest_json_sha256": sha256_if_exists(latest_json),
        }
        report["overall_passed"] = True
    except BaseException as exc:
        report["overall_passed"] = False
        report["error"] = str(exc)
        if report["steps"] and report["steps"][0]["status"] == "RUNNING":
            report["steps"][0]["status"] = "FAIL"
            report["steps"][0]["exit_code"] = 1
        report["finished_utc"] = datetime.datetime.now(datetime.timezone.utc).isoformat()
        report["total_duration_sec"] = round(time.perf_counter() - t_total, 2)
        write_report(report_path, report)
        if isinstance(exc, SystemExit):
            raise
        raise SystemExit(str(exc)) from exc

    report["finished_utc"] = datetime.datetime.now(datetime.timezone.utc).isoformat()
    report["total_duration_sec"] = round(time.perf_counter() - t_total, 2)
    write_report(report_path, report)

    print(
        f"\n[BUILD_ALL SUCCESS] build_id={build_id} | version={version} | dirty={report['git_dirty']} | "
        f"gpu_tests={report['gpu_tests_status']} | total={report['total_duration_sec']:.1f}s | report={report_path}"
    )


if __name__ == "__main__":
    main()
