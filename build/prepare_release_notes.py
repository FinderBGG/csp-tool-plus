"""Prepare final GitHub Release body from RELEASE_NOTES.md using live built Setup.exe metadata.

Replaces invisible HTML comment markers with the exact byte size, MiB size, and SHA-256 of
the actual CI-built installer so RELEASE_NOTES.md in git never carries stale hashes or raw
template placeholders.
"""
from __future__ import annotations

import hashlib
import pathlib
import re
import sys

REPO_OWNER = "FinderBGG"
REPO_NAME = "csp-tool-plus"


def prepare_body(body_text: str, setup_path: pathlib.Path, tag_name: str) -> tuple[str, int, str]:
    if not setup_path.is_file():
        raise RuntimeError(f"Missing Setup.exe: {setup_path}")
    if "{{" in body_text or "}}" in body_text:
        raise RuntimeError("Unresolved template placeholder ('{{' / '}}') found in release body")

    size_bytes = setup_path.stat().st_size
    size_mib = size_bytes / (1024 * 1024)
    sha256 = hashlib.sha256(setup_path.read_bytes()).hexdigest()

    text = re.sub(
        r"<!--\s*ci:size-mib:start\s*-->.*?<!--\s*ci:size-mib:end\s*-->",
        f" · {size_mib:.2f} MiB",
        body_text,
        flags=re.S,
    )
    sums_url = f"https://github.com/{REPO_OWNER}/{REPO_NAME}/releases/download/{tag_name}/SHA256SUMS.txt"
    checksum_block = (
        f"本次安装包为 {size_bytes:,} 字节。若 SHA-256 与下方不同，请先停止安装并重新核对来源。\n\n"
        f"Expected size is {size_bytes:,} bytes. If the SHA-256 differs from the value below, stop and check the download source.\n\n"
        f"```text\n{sha256}\n```\n\n"
        f"GitHub 下载名用点号分隔，[SHA256SUMS.txt]({sums_url}) 中对应的文件名为空格版 `{setup_path.name}`。\n\n"
        f"The browser download uses dots. [SHA256SUMS.txt]({sums_url}) lists the same installer with spaces in its name (`{setup_path.name}`)."
    )
    text = re.sub(
        r"<!--\s*ci:checksum-block:start\s*-->.*?<!--\s*ci:checksum-block:end\s*-->",
        checksum_block,
        text,
        flags=re.S,
    )
    if "<!-- ci:" in text:
        raise RuntimeError("Unreplaced CI marker remains in prepared release body")
    return text, size_bytes, sha256


def main(argv: list[str]) -> int:
    if len(argv) != 4:
        print("Usage: prepare_release_notes.py <body_file> <setup_exe> <tag_name>", file=sys.stderr)
        return 2
    body_path = pathlib.Path(argv[1])
    setup_path = pathlib.Path(argv[2])
    tag_name = argv[3].strip()
    prepared, size_bytes, sha256 = prepare_body(body_path.read_text(encoding="utf-8"), setup_path, tag_name)
    body_path.write_bytes(prepared.encode("utf-8"))
    print(f"Prepared release body ({len(prepared)} chars) | size={size_bytes} B ({size_bytes / (1024 * 1024):.2f} MiB) | sha256={sha256}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
