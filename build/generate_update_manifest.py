"""Generate and validate the public static update feed (latest.json) for CSP Tool PLUS.

Design & Security Rules:
  - Single source of truth: reads out/release/manifest.json + profiles/index.json + VERSION.
  - Zero telemetry, zero concrete host version strings (only opaque host SHA-256 digests).
  - Zero local paths or OS usernames (S01 sanitized).
  - Zero Python `assert` (B04 safe under `python -O`).
  - Canonical LF line endings and deterministic JSON key ordering.
"""
from __future__ import annotations

import argparse
import datetime
import json
import os
import pathlib
import re
import sys
import urllib.parse

BUILD_DIR = pathlib.Path(__file__).resolve().parent
REPO_ROOT = BUILD_DIR.parent
sys.path.insert(0, str(BUILD_DIR))
import common_build_config as cfg

REPO_OWNER = "FinderBGG"
REPO_NAME = "csp-tool-plus"
GITHUB_REPO_URL = f"https://github.com/{REPO_OWNER}/{REPO_NAME}"

HEX64_RE = re.compile(r"^[0-9a-f]{64}$", re.ASCII)
MAX_FEED_BYTES = 32768

DEFAULT_NOTES_ZH = "包含最新兼容性、稳定性与性能优化。更新前请先保存作品并退出主程序，详见发布页说明。"
DEFAULT_NOTES_EN = "Includes the latest compatibility, stability, and performance updates. Save your work and close the host application before updating; see the release page for details."

_MD_LINK_RE = re.compile(r"\[([^\]]+)\]\([^)]+\)")
_MD_EMPH_RE = re.compile(r"(\*\*|__|`|\*)")


def _strip_markdown_inline(text: str) -> str:
    s = _MD_LINK_RE.sub(r"\1", text)
    s = _MD_EMPH_RE.sub("", s)
    s = re.sub(r"\s+", " ", s).strip()
    return s


def extract_release_notes_summary(release_notes_path: pathlib.Path | None) -> tuple[str | None, str | None]:
    """Extract concise plain-text zh-CN / en-US update summaries from RELEASE_NOTES.md.

    Priority:
      1. Explicit hidden comments: `<!-- update-notes-zh: ... -->` / `<!-- update-notes-en: ... -->`
      2. First plain paragraph under `## 简体中文` and `## English` headings.
    """
    if release_notes_path is None or not release_notes_path.is_file():
        return None, None
    text = release_notes_path.read_text(encoding="utf-8")

    zh_m = re.search(r"<!--\s*update-notes-zh:\s*(.+?)\s*-->", text)
    en_m = re.search(r"<!--\s*update-notes-en:\s*(.+?)\s*-->", text)
    zh_note = _strip_markdown_inline(zh_m.group(1)) if zh_m else None
    en_note = _strip_markdown_inline(en_m.group(1)) if en_m else None

    if zh_note and en_note:
        return zh_note, en_note

    section: str | None = None
    para_lines: dict[str, list[str]] = {"zh": [], "en": []}
    done: set[str] = set()
    for raw in text.splitlines():
        line = raw.strip()
        if line.startswith("## "):
            heading = line[3:].strip()
            if heading == "简体中文":
                section = "zh"
            elif heading.lower() == "english":
                section = "en"
            else:
                section = None
            continue
        if section is None or section in done:
            continue
        if not line:
            if para_lines[section]:
                done.add(section)
            continue
        if line.startswith(("<!--", "-", "*", "#", "<", "|", ">")):
            if para_lines[section]:
                done.add(section)
            continue
        para_lines[section].append(line)

    if not zh_note and para_lines["zh"]:
        zh_note = _strip_markdown_inline(" ".join(para_lines["zh"]))
    if not en_note and para_lines["en"]:
        en_note = _strip_markdown_inline(" ".join(para_lines["en"]))
    return zh_note or None, en_note or None


def require(cond: bool, msg: str) -> None:
    if not cond:
        raise RuntimeError(msg)


def assert_sanitized_feed_text(text: str) -> None:
    require(len(text.encode("utf-8")) <= MAX_FEED_BYTES, f"latest.json exceeds {MAX_FEED_BYTES} byte budget")
    require("\r" not in text, "latest.json must use canonical LF line endings")
    if re.search(r"[A-Za-z]:\\", text):
        raise RuntimeError("S01 FAILED: latest.json contains an absolute Windows drive path!")
    for forbidden in ("Users\\", "Users/", "C:\\", "D:\\", "E:\\"):
        if forbidden.lower() in text.lower():
            raise RuntimeError(f"S01 FAILED: latest.json contains forbidden private path token {forbidden!r}")
    cur_user = os.environ.get("USERNAME", "")
    if len(cur_user) >= 4 and cur_user.lower() in text.lower():
        raise RuntimeError("S01 FAILED: latest.json contains current OS USERNAME!")


def validate_https_url(url: str, label: str) -> None:
    require(isinstance(url, str) and len(url) >= 12 and len(url) <= 512, f"Invalid {label} length")
    parsed = urllib.parse.urlparse(url)
    require(parsed.scheme == "https", f"{label} must use https://, got {url!r}")
    require(bool(parsed.netloc) and "@" not in parsed.netloc, f"{label} has invalid authority: {url!r}")
    require(not parsed.query and not parsed.fragment, f"{label} must not carry query/fragment parameters: {url!r}")


def validate_feed_document(doc: dict) -> None:
    require(isinstance(doc, dict), "latest.json root must be a JSON object")
    require(doc.get("schemaVersion") == 1, f"Unsupported schemaVersion: {doc.get('schemaVersion')!r}")
    require(doc.get("channel") == "stable", f"Unsupported channel: {doc.get('channel')!r}")

    ver = doc.get("version")
    require(isinstance(ver, str), "Missing version string")
    cfg.validate_version_tag(ver)

    pub = doc.get("publishedAt")
    require(isinstance(pub, str) and len(pub) >= 19 and pub.endswith("Z"), f"Invalid publishedAt UTC timestamp: {pub!r}")

    rel_url = doc.get("releasePageUrl")
    validate_https_url(rel_url, "releasePageUrl")
    require(
        rel_url.startswith(f"{GITHUB_REPO_URL}/releases/"),
        f"releasePageUrl must point to official GitHub releases: {rel_url!r}",
    )

    asset = doc.get("asset")
    require(isinstance(asset, dict), "Missing asset object")
    fname = asset.get("fileName")
    require(
        isinstance(fname, str)
        and fname.endswith("-Setup.exe")
        and "/" not in fname
        and "\\" not in fname
        and ".." not in fname,
        f"Invalid asset.fileName: {fname!r}",
    )
    size = asset.get("size")
    require(isinstance(size, int) and not isinstance(size, bool) and 100_000 <= size <= 200_000_000, f"Invalid asset.size: {size!r}")
    sha = asset.get("sha256")
    require(isinstance(sha, str) and bool(HEX64_RE.fullmatch(sha)), f"Invalid asset.sha256: {sha!r}")

    urls = asset.get("urls")
    require(isinstance(urls, list) and 1 <= len(urls) <= 4, "asset.urls must contain 1..4 HTTPS URLs")
    for u in urls:
        validate_https_url(u, "asset.urls[]")

    notes = doc.get("notes")
    require(isinstance(notes, dict), "Missing notes object")
    for lang_key in ("zh-CN", "en-US"):
        val = notes.get(lang_key)
        require(isinstance(val, str) and 1 <= len(val) <= 2000, f"Invalid notes[{lang_key!r}]")

    hosts = doc.get("supportedHostSha256")
    require(isinstance(hosts, list) and len(hosts) >= 1, "supportedHostSha256 must be a non-empty list")
    for h in hosts:
        require(isinstance(h, str) and bool(HEX64_RE.fullmatch(h)), f"Invalid supportedHostSha256 entry: {h!r}")
    require(len(hosts) == len(set(hosts)), "Duplicate hash in supportedHostSha256")


def build_update_manifest(
    release_manifest_path: pathlib.Path,
    profiles_index_path: pathlib.Path,
    output_path: pathlib.Path,
    notes_zh: str | None = None,
    notes_en: str | None = None,
    mirror_base_url: str | None = None,
    published_at: str | None = None,
    release_notes_path: pathlib.Path | None = None,
) -> dict:
    require(release_manifest_path.is_file(), f"Missing release manifest: {release_manifest_path}")
    require(profiles_index_path.is_file(), f"Missing profiles index: {profiles_index_path}")

    rel_doc = json.loads(release_manifest_path.read_text(encoding="utf-8"))
    idx_doc = json.loads(profiles_index_path.read_text(encoding="utf-8"))

    version = str(rel_doc.get("version", "")).strip()
    cfg.validate_version_tag(version)

    installer_name = str(rel_doc.get("installer_name", "")).strip()
    installer_bytes = int(rel_doc.get("installer_bytes", 0))
    installer_sha256 = str(rel_doc.get("installer_sha256", "")).strip().lower()

    host_hashes = sorted({
        str(entry["sha256"]).strip().lower()
        for entry in idx_doc.get("profiles", [])
        if isinstance(entry, dict) and entry.get("sha256")
    })
    require(len(host_hashes) >= 1, "profiles/index.json contains 0 host hashes")

    # GitHub Releases normalizes spaces in uploaded asset filenames to dots ('.').
    github_asset_name = re.sub(r"\s+", ".", installer_name)
    encoded_github_name = urllib.parse.quote(github_asset_name, safe="-_.~")
    encoded_mirror_name = urllib.parse.quote(installer_name, safe="-_.~")
    tag = f"v{version}"
    canonical_download_url = f"{GITHUB_REPO_URL}/releases/download/{tag}/{encoded_github_name}"

    urls: list[str] = []
    if mirror_base_url and mirror_base_url.strip():
        base = mirror_base_url.strip().rstrip("/")
        validate_https_url(base, "mirror_base_url")
        urls.append(f"{base}/{tag}/{encoded_mirror_name}")
    urls.append(canonical_download_url)

    if published_at:
        pub_utc = published_at.strip()
    else:
        raw_created = str(rel_doc.get("created_utc", "")).strip()
        if raw_created:
            dt = datetime.datetime.fromisoformat(raw_created.replace("Z", "+00:00")).astimezone(datetime.timezone.utc)
        else:
            dt = datetime.datetime.now(datetime.timezone.utc)
        pub_utc = dt.strftime("%Y-%m-%dT%H:%M:%SZ")

    extracted_zh, extracted_en = extract_release_notes_summary(release_notes_path)
    final_notes_zh = (notes_zh or "").strip() or extracted_zh or DEFAULT_NOTES_ZH
    final_notes_en = (notes_en or "").strip() or extracted_en or DEFAULT_NOTES_EN

    doc = {
        "schemaVersion": 1,
        "channel": "stable",
        "version": version,
        "publishedAt": pub_utc,
        "releasePageUrl": f"{GITHUB_REPO_URL}/releases/tag/{tag}",
        "asset": {
            "fileName": installer_name,
            "size": installer_bytes,
            "sha256": installer_sha256,
            "urls": urls,
        },
        "notes": {
            "zh-CN": final_notes_zh,
            "en-US": final_notes_en,
        },
        "supportedHostSha256": host_hashes,
    }

    validate_feed_document(doc)
    text = json.dumps(doc, indent=2, ensure_ascii=False) + "\n"
    assert_sanitized_feed_text(text)

    output_path.parent.mkdir(parents=True, exist_ok=True)
    output_path.write_bytes(text.encode("utf-8"))
    return doc


def verify_update_manifest(feed_path: pathlib.Path, expected_manifest_path: pathlib.Path | None = None) -> dict:
    require(feed_path.is_file(), f"Missing update feed file: {feed_path}")
    raw = feed_path.read_bytes()
    text = raw.decode("utf-8")
    assert_sanitized_feed_text(text)
    doc = json.loads(text)
    validate_feed_document(doc)

    if expected_manifest_path is not None:
        require(expected_manifest_path.is_file(), f"Missing expected release manifest: {expected_manifest_path}")
        rel = json.loads(expected_manifest_path.read_text(encoding="utf-8"))
        require(doc["version"] == rel["version"], "latest.json version mismatch vs manifest.json")
        require(doc["asset"]["fileName"] == rel["installer_name"], "latest.json fileName mismatch vs manifest.json")
        require(doc["asset"]["size"] == rel["installer_bytes"], "latest.json size mismatch vs manifest.json")
        require(doc["asset"]["sha256"] == rel["installer_sha256"], "latest.json sha256 mismatch vs manifest.json")
    return doc


def run_self_test() -> None:
    import tempfile
    with tempfile.TemporaryDirectory(prefix="cspplus-feed-test-") as td:
        tdp = pathlib.Path(td)
        rel_mf = tdp / "manifest.json"
        rel_mf.write_text(
            json.dumps({
                "version": "1.1.0",
                "created_utc": "2026-12-25T10:00:00+00:00",
                "installer_name": "CSP Tool PLUS-1.1.0-Setup.exe",
                "installer_bytes": 4684288,
                "installer_sha256": "a" * 64,
            }),
            encoding="utf-8",
        )
        out_feed = tdp / "latest.json"
        doc = build_update_manifest(
            rel_mf,
            REPO_ROOT / "profiles" / "index.json",
            out_feed,
            mirror_base_url="https://dl.example.com/releases",
        )
        require(len(doc["asset"]["urls"]) == 2, "Expected mirror + canonical URL")
        require(doc["asset"]["urls"][0] == "https://dl.example.com/releases/v1.1.0/CSP%20Tool%20PLUS-1.1.0-Setup.exe", "Mirror URL mismatch")
        require(doc["asset"]["urls"][1] == f"{GITHUB_REPO_URL}/releases/download/v1.1.0/CSP.Tool.PLUS-1.1.0-Setup.exe", "Canonical GitHub asset URL mismatch")
        verify_update_manifest(out_feed, rel_mf)

        rejected = False
        try:
            build_update_manifest(rel_mf, REPO_ROOT / "profiles" / "index.json", out_feed, mirror_base_url="http://insecure.example")
        except RuntimeError:
            rejected = True
        require(rejected, "Non-HTTPS mirror must be rejected")

        bad_doc = dict(doc)
        bad_doc["releasePageUrl"] = "https://evil.example/releases"
        rejected = False
        try:
            validate_feed_document(bad_doc)
        except RuntimeError:
            rejected = True
        require(rejected, "Untrusted releasePageUrl must be rejected")

        sample_notes = tdp / "RELEASE_NOTES.md"
        sample_notes.write_text(
            "# CSP Tool PLUS 1.1.0 — Test\n\n"
            "## 简体中文\n\n"
            "本次更新加入 **CSP 5.0.4** 兼容配置与更安全的回滚保护。\n\n"
            "## English\n\n"
            "Adds **CSP 5.0.4** support and safer rollback checks.\n",
            encoding="utf-8",
        )
        doc_from_notes = build_update_manifest(
            rel_mf,
            REPO_ROOT / "profiles" / "index.json",
            out_feed,
            release_notes_path=sample_notes,
        )
        require("CSP 5.0.4" in doc_from_notes["notes"]["zh-CN"] and "**" not in doc_from_notes["notes"]["zh-CN"], "Expected stripped zh-CN release summary")
        require("CSP 5.0.4" in doc_from_notes["notes"]["en-US"] and "**" not in doc_from_notes["notes"]["en-US"], "Expected stripped en-US release summary")


def main() -> None:
    ap = argparse.ArgumentParser(description="Generate or verify CSP Tool PLUS latest.json update feed.")
    ap.add_argument("--manifest", type=pathlib.Path, default=cfg.OUT_ROOT / "release" / "manifest.json")
    ap.add_argument("--profiles-index", type=pathlib.Path, default=REPO_ROOT / "profiles" / "index.json")
    ap.add_argument("--output", type=pathlib.Path, default=cfg.OUT_ROOT / "release" / "latest.json")
    ap.add_argument("--release-notes", type=pathlib.Path, default=REPO_ROOT / "RELEASE_NOTES.md")
    ap.add_argument("--notes-zh", default=None)
    ap.add_argument("--notes-en", default=None)
    ap.add_argument("--mirror-base-url", default=os.environ.get("CSPPLUS_MIRROR_BASE_URL", ""))
    ap.add_argument("--verify", type=pathlib.Path, default=None, help="Verify an existing latest.json file")
    ap.add_argument("--self-test", action="store_true", help="Run offline generator & validator self-tests")
    args = ap.parse_args()

    if args.self_test:
        run_self_test()
        print("[UPDATE FEED SELF-TEST PASS]")
        return

    if args.verify is not None:
        doc = verify_update_manifest(args.verify, args.manifest if args.manifest.is_file() else None)
        print(f"[UPDATE FEED OK] {args.verify} | version={doc['version']} | hosts={len(doc['supportedHostSha256'])}")
        return

    doc = build_update_manifest(
        release_manifest_path=args.manifest,
        profiles_index_path=args.profiles_index,
        output_path=args.output,
        notes_zh=args.notes_zh,
        notes_en=args.notes_en,
        mirror_base_url=args.mirror_base_url or None,
        release_notes_path=args.release_notes,
    )
    print(
        f"[UPDATE FEED GENERATED] {args.output} | version={doc['version']} | "
        f"asset={doc['asset']['fileName']} ({doc['asset']['size']:,} B) | hosts={len(doc['supportedHostSha256'])}"
    )


if __name__ == "__main__":
    main()
