#!/usr/bin/env python3
"""Static audit verifying zero hardcoded CSP host RVAs in brush logic files."""
import glob
import os
import pathlib
import re
import sys

SCRIPT_DIR = pathlib.Path(__file__).resolve().parent
BRUSH_LAB_DIR = SCRIPT_DIR.parent
REPO_ROOT = BRUSH_LAB_DIR.parent
BRUSH_BRIDGE_DIR = REPO_ROOT / "modules" / "brush_bridge"

# Known non-RVA hex constants (Windows virtual address floor, DOS header cap, RGB colors, FNV/hash constants, masks)
ALLOWED_NON_RVA_HEX = {
    "0x10000", "0x100000", "0x1000000",
    "0x555555", "0x55555555",
    "0xffffff", "0x00ffffff", "0x800000", "0xff0000",
    "0x12efab", "0xfa4103", "0x4356ab", "0x88cc11", "0x42719b", "0xfefdfa", "0x3071a9",
    "0xff5157", "0xff515700", "0x9e3779b1", "0xff51afd7ed558ccd",
    "0x80000000", "0x7fffffff",
}

HEX_RVA_RE = re.compile(r"\b0x[0-9a-fA-F]{5,7}\b")
STRING_LIT_RE = re.compile(r'"(?:\\.|[^"\\])*"')


def scan_files():
    candidates = (
        glob.glob(str(BRUSH_LAB_DIR / "*.h"))
        + glob.glob(str(BRUSH_LAB_DIR / "*.cpp"))
        + glob.glob(str(BRUSH_LAB_DIR / "*.inc"))
        + glob.glob(str(BRUSH_BRIDGE_DIR / "Brush*"))
        + glob.glob(str(BRUSH_BRIDGE_DIR / "CspModBrushBridge*"))
    )
    hits = []
    scanned = 0
    for fpath in sorted(set(candidates)):
        bn = os.path.basename(fpath)
        if not bn.endswith((".h", ".cpp", ".inc")):
            continue
        if "Profile" in bn or "test" in bn.lower():
            continue
        scanned += 1
        with open(fpath, "r", encoding="utf-8", errors="ignore") as f:
            in_block_comment = False
            for lineno, raw in enumerate(f, 1):
                line = raw
                if in_block_comment:
                    end = line.find("*/")
                    if end == -1:
                        continue
                    line = line[end + 2:]
                    in_block_comment = False
                while "/*" in line:
                    start = line.find("/*")
                    end = line.find("*/", start + 2)
                    if end == -1:
                        line = line[:start]
                        in_block_comment = True
                        break
                    line = line[:start] + line[end + 2:]
                code = line.split("//")[0]
                code = STRING_LIT_RE.sub("", code)
                for m in HEX_RVA_RE.finditer(code):
                    val = m.group(0).lower()
                    if val not in ALLOWED_NON_RVA_HEX:
                        hits.append((fpath, lineno, val, raw.strip()[:120]))
    return scanned, hits


def main():
    scanned, hits = scan_files()
    if hits:
        print(f"[FAIL] Found {len(hits)} hardcoded RVA(s) across {scanned} brush logic files:", file=sys.stderr)
        for fpath, lineno, val, preview in hits:
            print(f"  {os.path.basename(fpath)}:{lineno}: {val} | {preview}", file=sys.stderr)
        return 1
    print(f"[PASS] Zero hardcoded CSP host RVAs across {scanned} brush logic files (BrushLab + CSPMOD Brush*)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
