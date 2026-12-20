"""Preflight Profile v2 Integrity & Canonical-LF Verifier (B01 / B04).

Uses explicit exceptions (never Python assert) so validation stays active under `python -O`.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import pathlib
import sys

sys.stdout.reconfigure(encoding="utf-8")

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
PROFILES_DIR = REPO_ROOT / "profiles"


class ProfileIntegrityError(RuntimeError):
    pass


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def verify_profiles(profiles_dir: pathlib.Path = PROFILES_DIR, require_lf: bool = True) -> dict:
    index_path = profiles_dir / "index.json"
    if not index_path.is_file():
        raise ProfileIntegrityError(f"Missing profiles index: {index_path}")

    index_bytes = index_path.read_bytes()
    if require_lf and b"\r" in index_bytes:
        raise ProfileIntegrityError(f"profiles/index.json contains CR bytes (expected canonical LF): {index_path}")

    try:
        index_doc = json.loads(index_bytes.decode("utf-8"))
    except Exception as exc:
        raise ProfileIntegrityError(f"Failed to parse {index_path}: {exc}") from exc

    if index_doc.get("schemaVersion") != 2 or index_doc.get("pluginAbiVersion") != 2:
        raise ProfileIntegrityError(
            f"Unsupported index schemaVersion={index_doc.get('schemaVersion')} pluginAbiVersion={index_doc.get('pluginAbiVersion')}"
        )

    entries = index_doc.get("profiles")
    if not isinstance(entries, list) or len(entries) < 4:
        raise ProfileIntegrityError(f"Expected >= 4 profiles in {index_path}, found {len(entries) if isinstance(entries, list) else 'invalid'}")

    if index_doc.get("profileCount") != len(entries):
        raise ProfileIntegrityError(f"profileCount={index_doc.get('profileCount')} != len(profiles)={len(entries)}")

    seen_shas: set[str] = set()
    checked: list[dict] = []
    for entry in entries:
        host_sha = str(entry.get("sha256", "")).lower()
        rel_file = str(entry.get("file", ""))
        if len(host_sha) != 64 or host_sha in seen_shas:
            raise ProfileIntegrityError(f"Invalid or duplicate host sha256 in index.json: {host_sha!r}")
        seen_shas.add(host_sha)
        if rel_file != f"{host_sha}.json":
            raise ProfileIntegrityError(f"Profile filename mismatch: expected {host_sha}.json, got {rel_file}")

        pfile = profiles_dir / rel_file
        if not pfile.is_file():
            raise ProfileIntegrityError(f"Missing profile JSON: {pfile}")

        pbytes = pfile.read_bytes()
        if require_lf and b"\r" in pbytes:
            raise ProfileIntegrityError(f"Profile file contains CR bytes (expected canonical LF): {pfile}")

        actual_size = len(pbytes)
        expected_size = entry.get("fileSize")
        if actual_size != expected_size:
            raise ProfileIntegrityError(
                f"Profile fileSize mismatch for {rel_file}: actual={actual_size} expected={expected_size}"
            )

        actual_sha = sha256_bytes(pbytes)
        expected_sha = str(entry.get("fileSha256", "")).lower()
        if actual_sha != expected_sha:
            raise ProfileIntegrityError(
                f"Profile fileSha256 mismatch for {rel_file}: actual={actual_sha} expected={expected_sha}"
            )

        if entry.get("crossChannelCollisions") != 0:
            raise ProfileIntegrityError(f"Non-zero crossChannelCollisions in {rel_file}: {entry.get('crossChannelCollisions')}")

        try:
            pdoc = json.loads(pbytes.decode("utf-8"))
        except Exception as exc:
            raise ProfileIntegrityError(f"Failed to parse profile JSON {pfile}: {exc}") from exc

        doc_host_sha = str(pdoc.get("host", {}).get("sha256", "")).lower()
        if doc_host_sha != host_sha:
            raise ProfileIntegrityError(
                f"Internal host.sha256 mismatch in {rel_file}: doc={doc_host_sha} index={host_sha}"
            )

        checked.append({
            "file": rel_file,
            "hostSha256": host_sha,
            "fileSize": actual_size,
            "fileSha256": actual_sha,
            "profileRevision": entry.get("profileRevision"),
        })

    return {
        "passed": True,
        "profilesDir": str(profiles_dir),
        "indexSha256": sha256_bytes(index_bytes),
        "indexBytes": len(index_bytes),
        "profilesChecked": len(checked),
        "profiles": checked,
    }


def main() -> None:
    ap = argparse.ArgumentParser(description="Verify Profile v2 canonical LF bytes and index SHA-256 integrity.")
    ap.add_argument("--profiles-dir", type=pathlib.Path, default=PROFILES_DIR)
    args = ap.parse_args()
    result = verify_profiles(args.profiles_dir.resolve(), require_lf=True)
    print(json.dumps(result, indent=2, ensure_ascii=False))


if __name__ == "__main__":
    main()
