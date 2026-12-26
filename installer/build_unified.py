"""Build unified multi-version CSP Tool PLUS Setup.exe (Profile v2 + built-in BrushLab).

Hardened for:
  - B01: Delegates profile verification to build/check_profiles.py (canonical LF + SHA-256)
  - B04: Explicit RuntimeError checks everywhere (zero Python `assert`; safe under `python -O`)
  - B08: Single version source from repo VERSION file (validated SemVer MAJOR.MINOR.PATCH)
  - I06: Enables <longPathAware>true</longPathAware> in embedded application manifest
  - S01: Public out/release/manifest.json is strictly sanitized (0 local paths, 0 discovered hosts)
         and scanned for absolute path / username leaks; local debug evidence stays in out/installer-work/
  - L01 / L03: Generates bilingual offline notices directly from root LICENSE, NOTICE, and
         THIRD_PARTY_NOTICES.md, verifies full canonical license paragraphs verbatim, and exports
         LICENSE / NOTICE / THIRD_PARTY_NOTICES.md alongside Setup.exe in out/release/.
"""
from __future__ import annotations

from pathlib import Path
import argparse
import datetime
import gzip
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile

SRC = Path(__file__).resolve().parent
REPO = SRC.parent

sys.path.insert(0, str(REPO / "build"))
import common_build_config as cfg
import check_profiles
import generate_update_manifest
import pefile

BANNED_PE_RESIDUALS = (
    ("Sk" + "Canvas").encode("ascii"),
    ("lib" + "png").encode("ascii"),
    ("lib" + "webp").encode("ascii"),
    ("Cx" + "Image").encode("ascii"),
    ("dui" + "lib").encode("ascii"),
    ("Dui" + "Resource").encode("ascii"),
    ("Json::" + "Value").encode("ascii"),
    ("MM" + "mmmoko").encode("ascii"),
    ("Cat" + "Dui").encode("ascii"),
    ("nim_" + "duilib").encode("ascii"),
    ("TriglavPlug" + "InSDK").encode("ascii"),
    ("CELSYS_" + "Please").encode("ascii"),
    ("CSP" + "MODVP.dll").encode("ascii"),
)

ABS_WIN_PATH_ASCII_RE = re.compile(rb"(?i)[a-z]:\\[A-Za-z0-9_.\-\\ /]{4,240}")
ABS_WIN_PATH_UTF16_RE = re.compile(rb"(?i)[a-z]\x00:\x00\\\x00(?:[ -~]\x00){4,240}")

# L03: Audited, versioned canonical LF-normalized SHA-256 digests for EVERY independent legal text
# (PolyForm Noncommercial 1.0.0 LICENSE, project NOTICE, MinHook v1.3.4 BSD-2-Clause, HDE 32 C, HDE 64 C, ok_color.h MIT).
# Deleting or truncating ANY clause/paragraph in ANY component fails immediately rather than self-comparing modified input.
CANONICAL_LEGAL_DIGESTS = {
    "LICENSE_POLYFORM_1_0_0": "7779a554c40798f0f9c04960b82154d16dc0fa64349d401d24146e5c81f64093",
    "PROJECT_NOTICE": "47e8f66210cf25ec1eba4388f430b194c5bafd36db8d9af8035781808a41b2a1",
    "MINHOOK_V134_FULL_LICENSE": "621d5961e3e462ccae8faa39edca119362aa4ca69a73ccaa7592e2986c8eed11",
    "MINHOOK_MAIN_BSD2": "6357938c4f6f6df311000bce49cc810109558a776eb7bb98491908796337bd33",
    "HDE32_BSD2": "67a6fb89f8422d70d114a140edc55395ff2445fa7043f18d03bf8f70d07392ca",
    "HDE64_BSD2": "0bf752066d8e45c4822cb1199e725b1beed01542079cef0b3e99c607719a57ec",
    "OK_COLOR_MIT": "747577518e3859883e961f45d4099febda9f46ec0c664b844346a8327e577a1b",
}


def require(cond: bool, msg: str) -> None:
    if not cond:
        raise RuntimeError(msg)


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def extract_verbatim_code_blocks(md_text: str) -> list[str]:
    blocks = re.findall(r"```text\r?\n(.*?)\r?\n```", md_text, flags=re.DOTALL)
    require(len(blocks) >= 2, f"THIRD_PARTY_NOTICES.md must contain >= 2 verbatim ```text license blocks, found {len(blocks)}")
    return [b.replace("\r\n", "\n").strip() for b in blocks]


def build_and_verify_bilingual_notices(out_dir: Path, sync_assets: bool = False) -> tuple[Path, Path, dict]:
    """L01 + L03: Single-source generation from LICENSE + NOTICE + THIRD_PARTY_NOTICES.md + full paragraph checks."""
    license_path = REPO / "LICENSE"
    notice_path = REPO / "NOTICE"
    tp_path = REPO / "THIRD_PARTY_NOTICES.md"
    for p in (license_path, notice_path, tp_path):
        require(p.is_file(), f"Missing authoritative legal source file: {p}")

    license_text = license_path.read_text(encoding="utf-8").replace("\r\n", "\n").strip()
    notice_text = notice_path.read_text(encoding="utf-8").replace("\r\n", "\n").strip()
    tp_md = tp_path.read_text(encoding="utf-8").replace("\r\n", "\n")
    legal_blocks = extract_verbatim_code_blocks(tp_md)
    minhook_hde_block = legal_blocks[0]
    ok_color_block = legal_blocks[1]

    # L03: Independently verify EVERY canonical legal text against versioned SHA-256 digests
    # (PolyForm 1.0.0 LICENSE, NOTICE, MinHook BSD-2-Clause, HDE 32 C, HDE 64 C, and ok_color.h MIT),
    # plus vendored third_party/minhook/LICENSE.txt when present in the repository.
    def norm_sha(txt: str) -> str:
        return sha256_bytes(txt.replace("\r\n", "\n").strip().encode("utf-8"))

    require(
        norm_sha(license_text) == CANONICAL_LEGAL_DIGESTS["LICENSE_POLYFORM_1_0_0"],
        f"L03 verification failed: LICENSE canonical SHA-256 mismatch (got {norm_sha(license_text)})",
    )
    require(
        norm_sha(notice_text) == CANONICAL_LEGAL_DIGESTS["PROJECT_NOTICE"],
        f"L03 verification failed: NOTICE canonical SHA-256 mismatch (got {norm_sha(notice_text)})",
    )
    mh_sep_parts = minhook_hde_block.split("=" * 80)
    require(
        len(mh_sep_parts) == 3,
        "L03 verification failed: MinHook/HDE license block missing canonical separator structure",
    )
    minhook_main_part = mh_sep_parts[0].strip()
    hde_sep_parts = mh_sep_parts[2].strip().split("-" * 79)
    require(
        len(hde_sep_parts) == 2,
        "L03 verification failed: HDE32/HDE64 license block missing canonical separator structure",
    )
    hde32_part = hde_sep_parts[0].strip()
    hde64_part = hde_sep_parts[1].strip()

    require(
        norm_sha(minhook_main_part) == CANONICAL_LEGAL_DIGESTS["MINHOOK_MAIN_BSD2"],
        f"L03 verification failed: MinHook BSD-2-Clause text altered or incomplete (got {norm_sha(minhook_main_part)})",
    )
    require(
        norm_sha(hde32_part) == CANONICAL_LEGAL_DIGESTS["HDE32_BSD2"],
        f"L03 verification failed: HDE 32 C BSD-2-Clause text altered or incomplete (got {norm_sha(hde32_part)})",
    )
    require(
        norm_sha(hde64_part) == CANONICAL_LEGAL_DIGESTS["HDE64_BSD2"],
        f"L03 verification failed: HDE 64 C BSD-2-Clause text altered or incomplete (got {norm_sha(hde64_part)})",
    )
    require(
        norm_sha(minhook_hde_block) == CANONICAL_LEGAL_DIGESTS["MINHOOK_V134_FULL_LICENSE"],
        f"L03 verification failed: combined MinHook+HDE block digest mismatch (got {norm_sha(minhook_hde_block)})",
    )
    require(
        norm_sha(ok_color_block) == CANONICAL_LEGAL_DIGESTS["OK_COLOR_MIT"],
        f"L03 verification failed: ok_color.h MIT text altered or incomplete (got {norm_sha(ok_color_block)})",
    )
    vendored_mh_lic = REPO / "third_party" / "minhook" / "LICENSE.txt"
    if vendored_mh_lic.is_file():
        vendored_mh_text = vendored_mh_lic.read_text(encoding="utf-8-sig").replace("\r\n", "\n").strip()
        require(
            minhook_hde_block == vendored_mh_text,
            "L03 verification failed: THIRD_PARTY_NOTICES.md MinHook block differs from vendored third_party/minhook/LICENSE.txt",
        )

    # Verify required canonical paragraphs in source files before embedding
    required_clauses = [
        "# PolyForm Noncommercial License 1.0.0",
        "https://polyformproject.org/licenses/noncommercial/1.0.0",
        "Required Notice: Copyright 2026 xxluer (https://github.com/FinderBGG/csp-tool-plus)",
        "Copyright (C) 2009-2017 Tsuda Kageyu.",
        "Redistribution and use in source and binary forms, with or without",
        "Hacker Disassembler Engine 32 C",
        "Hacker Disassembler Engine 64 C",
        "Copyright (c) 2008-2009, Vyacheslav Patkov.",
        "Copyright (c) 2021 Björn Ottosson",
        "Permission is hereby granted, free of charge, to any person obtaining a copy of",
        'THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR',
    ]

    zh_intro = (
        "CSP Tool PLUS — 项目许可与第三方开源组件完整声明\n\n"
        "一、项目说明与许可范围\n"
        "本软件（CSP Tool PLUS）为独立自研的 Windows x64 绘图软件增强套件与事务型安装程序，包含：\n"
        "- CSPPlusCore.dll（核心运行时、原生 Win32/D2D 界面、色彩与调整层、V-HSV 与伴随增强）\n"
        "- AA_CSPPlusLoader.dll（极简宿主启动加载器）\n"
        "- CSP_BrushLab.dll（GPU/CPU 笔刷管线与交互优化引擎）\n"
        "- SmoothFilter_*.dll / SmoothFilter_NativePasses.dll（31 个 GPU 流畅滤镜与原生渲染通道）\n"
        "- 校验版运行时配置清单与带事务备份/自动恢复的独立安装器\n\n"
        "项目自有代码适用 PolyForm Noncommercial License 1.0.0（仅限非商业使用与非商业衍生分发；"
        "不含宿主主程序可执行文件、用户作品或第三方 SDK 头文件）。以下第三方组件各自适用其宽松开源许可。\n"
        "宿主软件的名称、商标与图标归其各自权利人所有。\n\n"
        "================================================================================\n"
        "二、必需版权通知（NOTICE）与完整项目许可（LICENSE）\n"
        "================================================================================\n"
    )

    en_intro = (
        "CSP Tool PLUS — Project License & Third-Party Open-Source Notices\n\n"
        "1. Project Overview & License Scope\n"
        "CSP Tool PLUS is an independent Windows x64 enhancement suite and transactional installer, including:\n"
        "- CSPPlusCore.dll (core runtime, native Win32/D2D UI, color & tonal adjustments, V-HSV, and workflow modules)\n"
        "- AA_CSPPlusLoader.dll (minimal host startup bootstrapper)\n"
        "- CSP_BrushLab.dll (GPU/CPU brush rendering pipeline and input optimization engine)\n"
        "- SmoothFilter_*.dll / SmoothFilter_NativePasses.dll (31 GPU smooth filters and native passes)\n"
        "- Verified runtime profile manifests and a transactional installer with backup & auto-recovery\n\n"
        "Project-owned code is licensed under PolyForm Noncommercial License 1.0.0 (noncommercial use and "
        "noncommercial derivative distribution only). Bundled third-party components retain their own permissive "
        "licenses below. This package contains no host executables, user artwork, personal settings, or vendor SDK headers.\n"
        "All host software names, trademarks, and icons belong to their respective owners.\n\n"
        "================================================================================\n"
        "2. Required Notice (NOTICE) & Full Project License (LICENSE)\n"
        "================================================================================\n"
    )

    tp_section_zh = (
        "\n\n================================================================================\n"
        "三、第三方开源组件完整许可（仅以下两项）\n"
        "================================================================================\n"
        "1. MinHook & HDE 32/64 (BSD-2-Clause) — 上游基线 v1.3.4 (c3fcafdc10146beb5919319d0683e44e3c30d537)\n"
        "   本地修改：仅 third_party/minhook/src/hook.c 增加 VirtualProtectCompat（VirtualProtectEx 回退，详见 LOCAL_MODIFICATIONS.md）\n"
        "--------------------------------------------------------------------------------\n"
        f"{minhook_hde_block}\n\n"
        "--------------------------------------------------------------------------------\n"
        "2. ok_color.h — Oklab Color Space Utilities (MIT License)\n"
        "   https://bottosson.github.io/misc/ok_color.h\n"
        "--------------------------------------------------------------------------------\n"
        f"{ok_color_block}\n"
    )

    tp_section_en = (
        "\n\n================================================================================\n"
        "3. Third-Party Open-Source Components (Complete List — 2 Components Only)\n"
        "================================================================================\n"
        "1. MinHook & HDE 32/64 (BSD-2-Clause) — Upstream baseline v1.3.4 (c3fcafdc10146beb5919319d0683e44e3c30d537)\n"
        "   Local modification: only third_party/minhook/src/hook.c adds VirtualProtectCompat (VirtualProtectEx fallback; see LOCAL_MODIFICATIONS.md)\n"
        "--------------------------------------------------------------------------------\n"
        f"{minhook_hde_block}\n\n"
        "--------------------------------------------------------------------------------\n"
        "2. ok_color.h — Oklab Color Space Utilities (MIT License)\n"
        "   https://bottosson.github.io/misc/ok_color.h\n"
        "--------------------------------------------------------------------------------\n"
        f"{ok_color_block}\n"
    )

    zh_full = (zh_intro + notice_text + "\n\n" + license_text + tp_section_zh).replace("\n", "\r\n")
    en_full = (en_intro + notice_text + "\n\n" + license_text + tp_section_en).replace("\n", "\r\n")

    banned_notices = ("MM" + "mmmoko", "Sk" + "ia", "dui" + "lib", "SD" + "L3", "Cx" + "Image", "TriglavPlug" + "InSDK")
    zh_gz = out_dir / "third-party-notices.gz"
    en_gz = out_dir / "third-party-notices-en.gz"

    for label, text, gz_path in (("zh", zh_full, zh_gz), ("en", en_full, en_gz)):
        raw = text.encode("utf-8")
        require(len(raw) <= 200000, f"Generated {label} notices exceed safe 200 KB bound: {len(raw)} B")
        gz_bytes = gzip.compress(raw, compresslevel=9, mtime=0)
        gz_path.write_bytes(gz_bytes)
        # Round-trip verify decompressed content against full canonical clauses & verbatim blocks
        decoded = gzip.decompress(gz_path.read_bytes()).decode("utf-8").replace("\r\n", "\n")
        for clause in required_clauses:
            require(clause in decoded, f"L03 verification failed ({label}): missing mandatory legal clause {clause!r}")
        require(license_text in decoded, f"L03 verification failed ({label}): full LICENSE text missing")
        require(minhook_hde_block in decoded, f"L03 verification failed ({label}): full MinHook/HDE BSD block missing")
        require(ok_color_block in decoded, f"L03 verification failed ({label}): full ok_color.h MIT block missing")
        for bad in banned_notices:
            require(bad.lower() not in decoded.lower(), f"Notice ({label}) contains banned legacy reference: {bad}")
        if sync_assets:
            target_asset = SRC / "assets" / gz_path.name
            target_asset.write_bytes(gz_bytes)

    meta = {
        "license_sha256": sha256_file(license_path),
        "notice_sha256": sha256_file(notice_path),
        "third_party_notices_md_sha256": sha256_file(tp_path),
        "embedded_zh_gz_sha256": sha256_file(zh_gz),
        "embedded_en_gz_sha256": sha256_file(en_gz),
    }
    return zh_gz, en_gz, meta


def assert_sanitized_public_manifest(manifest_text: str) -> None:
    """S01: Hard check ensuring no local drive paths, usernames, or discovered host paths leak into public manifest."""
    if re.search(r"[A-Za-z]:\\", manifest_text):
        raise RuntimeError("S01 FAILED: public manifest.json contains an absolute Windows drive path!")
    for forbidden in ("discover_targets_found", "installer_path", '"source":', "Users\\", "Users/"):
        if forbidden.lower() in manifest_text.lower():
            raise RuntimeError(f"S01 FAILED: public manifest.json contains forbidden private field/token {forbidden!r}")
    cur_user = os.environ.get("USERNAME", "")
    if len(cur_user) >= 4 and cur_user.lower() in manifest_text.lower():
        raise RuntimeError("S01 FAILED: public manifest.json contains current OS USERNAME!")


def pe_audit_components(dll_map: dict[str, Path], expected_core_exports: frozenset[str]) -> dict:
    report = {}
    exports_by_dll = {}
    imports_by_dll = {}
    for rel, path in dll_map.items():
        raw = path.read_bytes()
        pe = pefile.PE(data=raw)
        imports = {}
        for entry in getattr(pe, "DIRECTORY_ENTRY_IMPORT", []):
            dll_name = entry.dll.decode("ascii", errors="replace").lower()
            syms = [imp.name.decode("ascii", errors="replace") for imp in entry.imports if imp.name]
            imports[dll_name] = syms
        exports = set()
        forwarders = []
        exp_dir = getattr(pe, "DIRECTORY_ENTRY_EXPORT", None)
        if exp_dir:
            for s in exp_dir.symbols:
                if s.name:
                    exports.add(s.name.decode("ascii", errors="replace"))
                if s.forwarder:
                    forwarders.append(s.forwarder.decode("ascii", errors="replace"))
        pe.close()

        require(not forwarders, f"{rel} has forbidden export forwarders: {forwarders[:5]}")
        require(not any(e.startswith("SDL_") for e in exports), f"{rel} exports forbidden SDL_* symbols")
        for bad_imp in ("cspmod.dll", "cspmodvp.dll", "sdl3.dll"):
            require(bad_imp not in imports, f"{rel} statically imports forbidden {bad_imp}")
        for pat in BANNED_PE_RESIDUALS:
            require(pat not in raw, f"{rel} contains banned ASCII residual {pat!r}")
            require(pat.decode("ascii").encode("utf-16le") not in raw, f"{rel} contains banned UTF-16LE residual {pat!r}")
        # S01: Scan every packaged DLL for embedded local Windows absolute build paths (ASCII & UTF-16LE).
        ascii_paths = ABS_WIN_PATH_ASCII_RE.findall(raw)
        utf16_paths = ABS_WIN_PATH_UTF16_RE.findall(raw)
        require(
            not ascii_paths,
            f"S01 FAILED: {rel} embeds {len(ascii_paths)} ASCII absolute Windows path(s): "
            f"{[Path(p.decode('ascii', errors='replace')).name for p in ascii_paths[:5]]}",
        )
        require(
            not utf16_paths,
            f"S01 FAILED: {rel} embeds {len(utf16_paths)} UTF-16LE absolute Windows path(s): "
            f"{[Path(p.decode('utf-16le', errors='replace')).name for p in utf16_paths[:5]]}",
        )

        exports_by_dll[rel] = exports
        imports_by_dll[rel] = imports
        report[rel] = {
            "bytes": len(raw),
            "sha256": sha256_bytes(raw),
            "import_dlls": sorted(imports.keys()),
            "exports_count": len(exports),
        }

    core_path = dll_map["CSPPlusCore.dll"]
    require(core_path.stat().st_size < 4 * 1024 * 1024, "CSPPlusCore.dll exceeds 4 MB budget")
    require(
        exports_by_dll["CSPPlusCore.dll"] == expected_core_exports,
        f"CSPPlusCore.dll export table mismatch: missing={sorted(expected_core_exports - exports_by_dll['CSPPlusCore.dll'])} "
        f"extra={sorted(exports_by_dll['CSPPlusCore.dll'] - expected_core_exports)}",
    )
    core_k32 = set(imports_by_dll["CSPPlusCore.dll"].get("kernel32.dll", []))
    require("VirtualProtectEx" in core_k32 and "OpenProcess" in core_k32, "CSPPlusCore.dll missing VirtualProtectEx/OpenProcess")
    core_msvcp = set(imports_by_dll["CSPPlusCore.dll"].get("msvcp140.dll", []))
    if "_Mtx_lock" in core_msvcp:
        require("_Mtx_init_in_situ" in core_msvcp, "CSPPlusCore.dll missing _Mtx_init_in_situ (UDM CRT gate)")

    loader_path = dll_map["PlugIn/PAINT/AA_CSPPlusLoader.dll"]
    require(loader_path.stat().st_size < 64 * 1024, "AA_CSPPlusLoader.dll exceeds 64 KB budget")
    require(exports_by_dll["PlugIn/PAINT/AA_CSPPlusLoader.dll"] == {"TriglavPluginCall"}, "AA_CSPPlusLoader.dll export mismatch")
    loader_imp = imports_by_dll["PlugIn/PAINT/AA_CSPPlusLoader.dll"]
    require("csppluscore.dll" not in loader_imp and "msvcp140.dll" not in loader_imp, f"AA_CSPPlusLoader.dll forbidden import: {sorted(loader_imp)}")

    bl_imp = imports_by_dll["PlugIn/PAINT/CSP_BrushLab.dll"]
    require(not any("cspmod" in d or "csppluscore" in d for d in bl_imp), f"CSP_BrushLab.dll unexpected core import: {list(bl_imp)}")
    require("_Mtx_init_in_situ" in set(bl_imp.get("msvcp140.dll", [])), "CSP_BrushLab.dll missing _Mtx_init_in_situ (UDM CRT gate)")
    bl_k32 = set(bl_imp.get("kernel32.dll", []))
    require("VirtualProtectEx" in bl_k32 and "OpenProcess" in bl_k32, "CSP_BrushLab.dll missing VirtualProtectEx/OpenProcess")
    for exp in ("TriglavPluginCall", "CSPBrushLab_OpenPanelV1"):
        require(exp in exports_by_dll["PlugIn/PAINT/CSP_BrushLab.dll"], f"CSP_BrushLab.dll missing export {exp}")

    require("NativePasses_Execute" in exports_by_dll["SmoothFilter_NativePasses.dll"], "Missing NativePasses_Execute")
    require("csppluscore.dll" not in imports_by_dll["SmoothFilter_NativePasses.dll"], "NativePasses statically imports CSPPlusCore.dll")
    np_msvcp = set(imports_by_dll["SmoothFilter_NativePasses.dll"].get("msvcp140.dll", []))
    if "_Mtx_lock" in np_msvcp:
        require("_Mtx_init_in_situ" in np_msvcp, "NativePasses missing _Mtx_init_in_situ")

    udm_msvcp_env = os.environ.get("CSPPLUS_UDM_MSVCP140", "")
    udm_msvcp_path = Path(udm_msvcp_env) if udm_msvcp_env else None
    udm_msvcp_exports = None
    if udm_msvcp_path and udm_msvcp_path.is_file():
        upe = pefile.PE(str(udm_msvcp_path))
        udm_msvcp_exports = {s.name.decode("ascii", errors="replace") for s in upe.DIRECTORY_ENTRY_EXPORT.symbols if s.name}
        upe.close()
    for rel, imp in imports_by_dll.items():
        msvcp = set(imp.get("msvcp140.dll", []))
        if "_Mtx_lock" in msvcp:
            require("_Mtx_init_in_situ" in msvcp, f"{rel} uses _Mtx_lock without _Mtx_init_in_situ")
        if udm_msvcp_exports is not None and msvcp:
            miss = sorted(msvcp - udm_msvcp_exports)
            require(not miss, f"{rel} imports symbols missing in UDM old msvcp140.dll: {miss}")
        if rel.startswith("PlugIn/PAINT/SmoothFilter_"):
            require("TriglavPluginCall" in exports_by_dll[rel], f"{rel} missing TriglavPluginCall")
            require("csppluscore.dll" not in imp, f"{rel} statically imports CSPPlusCore.dll")

    return report


def verify_exe_win32_icon(exe_path: Path) -> None:
    """Verify Setup.exe embeds a Windows-spec multi-size RT_GROUP_ICON (16..128 32-bpp DIB + 256 PNG)."""
    expected_sizes = (16, 20, 24, 32, 40, 48, 64, 96, 128, 256)
    pe = pefile.PE(str(exe_path))
    try:
        require(hasattr(pe, "DIRECTORY_ENTRY_RESOURCE"), f"{exe_path.name} missing PE resource directory")
        rt_icons: dict[int, bytes] = {}
        group_data: bytes | None = None
        for rt in pe.DIRECTORY_ENTRY_RESOURCE.entries:
            rt_name = pefile.RESOURCE_TYPE.get(rt.struct.Id, str(rt.struct.Id))
            if rt_name == "RT_ICON":
                for e in rt.directory.entries:
                    lang = e.directory.entries[0]
                    rt_icons[int(e.id)] = pe.get_data(lang.data.struct.OffsetToData, lang.data.struct.Size)
            elif rt_name == "RT_GROUP_ICON" and group_data is None:
                e = rt.directory.entries[0]
                lang = e.directory.entries[0]
                group_data = pe.get_data(lang.data.struct.OffsetToData, lang.data.struct.Size)
    finally:
        pe.close()

    require(group_data is not None and len(group_data) >= 6, f"{exe_path.name} missing RT_GROUP_ICON")
    rsv, typ, cnt = struct.unpack_from("<HHH", group_data, 0)
    require(rsv == 0 and typ == 1 and cnt == len(expected_sizes),
            f"{exe_path.name} RT_GROUP_ICON header mismatch: rsv={rsv} typ={typ} count={cnt}")
    found_sizes: list[int] = []
    for i in range(cnt):
        w, h, _cc, _res, planes, bpp, bsize, nid = struct.unpack_from("<BBBBHHIH", group_data, 6 + i * 14)
        dim_w = 256 if w == 0 else w
        dim_h = 256 if h == 0 else h
        require(dim_w == dim_h and planes == 1 and bpp == 32,
                f"{exe_path.name} icon entry {i} invalid dimensions/bpp: {dim_w}x{dim_h} planes={planes} bpp={bpp}")
        payload = rt_icons.get(nid)
        require(payload is not None and len(payload) == bsize,
                f"{exe_path.name} missing or truncated RT_ICON id={nid}")
        if dim_w >= 256:
            require(payload[:8] == b"\x89PNG\r\n\x1a\n",
                    f"{exe_path.name} 256x256 RT_ICON id={nid} must be PNG")
        else:
            require(len(payload) >= 40, f"{exe_path.name} {dim_w}x{dim_w} RT_ICON too small")
            bi_size, bi_w, bi_h, bi_planes, bi_bpp, bi_comp = struct.unpack_from("<IiiHHI", payload, 0)
            require(
                bi_size == 40 and bi_w == dim_w and bi_h == dim_w * 2 and bi_planes == 1 and bi_bpp == 32 and bi_comp == 0,
                f"{exe_path.name} {dim_w}x{dim_w} RT_ICON must be uncompressed 32-bpp DIB (got size={bi_size} {bi_w}x{bi_h} bpp={bi_bpp} comp={bi_comp})",
            )
        found_sizes.append(dim_w)
    require(tuple(found_sizes) == expected_sizes,
            f"{exe_path.name} icon sizes mismatch: {found_sizes} != {list(expected_sizes)}")


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--version", default=None, help="Release version (SemVer MAJOR.MINOR.PATCH; defaults to VERSION file)")
    parser.add_argument("--out-dir", type=Path, default=cfg.OUT_ROOT / "installer-work")
    parser.add_argument("--deliver-dir", type=Path, default=cfg.OUT_ROOT / "release")
    parser.add_argument("--sync-assets", action="store_true", help="Also sync generated notice .gz copies into installer/assets/")
    args = parser.parse_args()

    version = cfg.read_repo_version() if args.version is None else args.version.strip()
    major, minor, patch = cfg.validate_version_tag(version)
    file_version = f"{major}.{minor}.{patch}.0"

    out = args.out_dir.resolve()
    out.mkdir(parents=True, exist_ok=True)
    deliver = args.deliver_dir.resolve()

    # B01: Independent canonical-LF & SHA-256 profile check (zero Python assert).
    profiles_dir = REPO / "profiles"
    check_profiles.verify_profiles(profiles_dir, require_lf=True)

    clean_filters_dir = cfg.OUT_ROOT / "filters" / "dlls"
    dll_sources = {
        "CSPPlusCore.dll": cfg.OUT_ROOT / "core" / "CSPPlusCore.dll",
        "SmoothFilter_NativePasses.dll": clean_filters_dir / "SmoothFilter_NativePasses.dll",
        "PlugIn/PAINT/CSP_BrushLab.dll": cfg.OUT_ROOT / "brushlab" / "CSP_BrushLab.dll",
        "PlugIn/PAINT/AA_CSPPlusLoader.dll": cfg.OUT_ROOT / "loader" / "AA_CSPPlusLoader.dll",
    }
    smooth_dlls = sorted(
        p for p in clean_filters_dir.glob("SmoothFilter_*.dll")
        if p.name != "SmoothFilter_NativePasses.dll"
    )
    require(len(smooth_dlls) == 31, f"Expected exactly 31 clean smooth filter DLLs in {clean_filters_dir}, got {len(smooth_dlls)}")
    for sf in smooth_dlls:
        require(sf.name.lower() != "smoothfilter_replacecolor.dll", "Retired ReplaceColor filter must not be packaged")
        dll_sources[f"PlugIn/PAINT/{sf.name}"] = sf

    for rel, path in dll_sources.items():
        require(path.is_file(), f"Missing staged component {rel}: {path}")

    pe_report = pe_audit_components(dll_sources, cfg.FROZEN_CORE_EXPORTS_22)

    index_path = profiles_dir / "index.json"
    index_bytes = index_path.read_bytes()
    index_doc = json.loads(index_bytes.decode("utf-8"))

    contents: dict[str, bytes] = {}
    manifest_files: dict[str, str] = {}
    for rel, path in dll_sources.items():
        raw = path.read_bytes()
        contents[rel] = raw
        manifest_files[rel] = sha256_bytes(raw)

    contents["profiles/index.json"] = index_bytes
    manifest_profiles: dict[str, dict] = {}
    for entry in index_doc["profiles"]:
        host_sha = entry["sha256"].lower()
        pfile = profiles_dir / entry["file"]
        pbytes = pfile.read_bytes()
        psha = sha256_bytes(pbytes)
        require(psha == entry["fileSha256"].lower(), f"Profile SHA mismatch vs index.json: {pfile}")
        require(entry["crossChannelCollisions"] == 0, f"Collisions detected in {pfile}")
        rel_profile = f"profiles/{host_sha}.json"
        contents[rel_profile] = pbytes
        manifest_profiles[host_sha] = {
            "DisplayName": entry["displayName"],
            "Family": entry["family"],
            "Version": entry["version"],
            "IsPacked": bool(entry["isPacked"]),
            "ProfileRevision": int(entry["profileRevision"]),
            "ProfileFile": rel_profile,
            "ProfileHash": psha,
            "ModulesTotal": int(entry["modulesTotal"]),
            "ModulesVerified": int(entry["modulesVerified"]),
            "Experimental": False,
        }

    aliases: dict[str, str] = {}
    canonical: dict[str, str] = {}
    for name in sorted(list(contents.keys())):
        data = contents[name]
        digest = sha256_bytes(data)
        if digest in canonical:
            aliases[name] = canonical[digest]
            del contents[name]
        else:
            canonical[digest] = name

    product = "CSP Tool PLUS"
    release_label = f"{product} {version} (Unified Profile v2 + BrushLab)"
    manifest = {
        "SchemaVersion": 2,
        "PluginAbiVersion": 2,
        "Release": release_label,
        "Version": version,
        "IncludesBrushLab": True,
        "Files": manifest_files,
        "ProfilesIndex": "profiles/index.json",
        "ProfilesIndexHash": sha256_bytes(index_bytes),
        "Profiles": manifest_profiles,
        "Aliases": aliases,
    }
    contents["manifest.json"] = json.dumps(manifest, ensure_ascii=False, separators=(",", ":")).encode("utf-8")

    payload_zip = out / "payload.zip"
    with zipfile.ZipFile(payload_zip, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        for name, data in sorted(contents.items()):
            info = zipfile.ZipInfo(name, date_time=(2026, 12, 3, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            zf.writestr(info, data, compresslevel=9)

    with zipfile.ZipFile(payload_zip, "r") as zf:
        require(zf.testzip() is None, "payload.zip CRC verification failed")
        expanded = {n: zf.read(n) for n in zf.namelist()}
        for k, target in aliases.items():
            expanded[k] = expanded[target]
        for rel, h in manifest_files.items():
            require(sha256_bytes(expanded[rel]) == h, f"payload.zip round-trip mismatch: {rel}")
        require(sha256_bytes(expanded["profiles/index.json"]) == manifest["ProfilesIndexHash"], "payload.zip index.json mismatch")
        for p in manifest_profiles.values():
            require(sha256_bytes(expanded[p["ProfileFile"]]) == p["ProfileHash"], f"payload.zip profile mismatch: {p['ProfileFile']}")

    payload_hash = sha256_file(payload_zip)
    # L04: No unvetted .ico assets may exist in installer/assets/ or be compiled into Setup.exe.
    stray_icos = sorted(p.name for p in (SRC / "assets").glob("*.ico")) if (SRC / "assets").is_dir() else []
    require(not stray_icos, f"L04 violation: forbidden unvetted .ico asset(s) present: {stray_icos}")

    # L01 + L03: Generate & verify offline notices directly from root LICENSE, NOTICE, THIRD_PARTY_NOTICES.md
    notices_zh, notices_en, notices_meta = build_and_verify_bilingual_notices(out, sync_assets=args.sync_assets)

    identity_cs = out / "PackageIdentity.cs"
    identity_cs.write_text(
        "public static class PackageIdentity {\n"
        + "".join(
            f"    public const string {k} = {json.dumps(v, ensure_ascii=False)};\n"
            for k, v in {
                "Release": release_label,
                "PayloadHash": payload_hash,
                "Brand": "UNIFIED",
                "ProductName": product,
                "Version": version,
                "IconResource": "",
            }.items()
        )
        + "}\n",
        encoding="utf-8",
    )

    asm_info_cs = out / "AssemblyInfo.cs"
    asm_info_cs.write_text(
        "using System.Reflection;\n"
        f'[assembly: AssemblyTitle({json.dumps(product)})]\n'
        f'[assembly: AssemblyProduct({json.dumps(product)})]\n'
        '[assembly: AssemblyDescription("Unified Windows x64 plugin installer (Profile v2 + BrushLab)")]\n'
        f'[assembly: AssemblyVersion("{file_version}")]\n'
        f'[assembly: AssemblyFileVersion("{file_version}")]\n',
        encoding="utf-8",
    )

    app_manifest = out / "app.manifest"
    app_manifest.write_text(
        f'''<?xml version="1.0" encoding="utf-8"?>
<assembly manifestVersion="1.0" xmlns="urn:schemas-microsoft-com:asm.v1">
  <assemblyIdentity version="{file_version}" name="ToolPlus.Unified.Setup"/>
  <trustInfo xmlns="urn:schemas-microsoft-com:asm.v3">
    <security>
      <requestedPrivileges>
        <requestedExecutionLevel level="asInvoker" uiAccess="false"/>
      </requestedPrivileges>
    </security>
  </trustInfo>
  <compatibility xmlns="urn:schemas-microsoft-com:compatibility.v1">
    <application>
      <supportedOS Id="{{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}}"/>
      <supportedOS Id="{{1f676c76-80e1-4239-95bb-83d0f6d0da78}}"/>
      <supportedOS Id="{{4a2f28e3-53b9-4441-ba9c-d69d4a4a6e38}}"/>
      <supportedOS Id="{{35138b9a-5d96-4fbd-8e2d-a2440225f93a}}"/>
    </application>
  </compatibility>
  <application xmlns="urn:schemas-microsoft-com:asm.v3">
    <windowsSettings>
      <dpiAware xmlns="http://schemas.microsoft.com/SMI/2005/WindowsSettings">true/pm</dpiAware>
      <dpiAwareness xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">PerMonitorV2, PerMonitor</dpiAwareness>
      <longPathAware xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">true</longPathAware>
    </windowsSettings>
  </application>
</assembly>
''',
        encoding="utf-8",
    )

    csc = cfg.find_csc()
    require(csc.is_file(), f"Missing csc.exe: {csc}")

    # L04: Generate build-time multi-resolution .ico from the repository's transparent brand PNG
    # (assets/branding/csp-tool-plus-icon.png -> out/installer-work/setup-programmatic.ico; zero .ico in repo).
    brand_icon_png = REPO / "assets" / "branding" / "csp-tool-plus-icon.png"
    require(brand_icon_png.is_file(), f"Missing brand icon PNG: {brand_icon_png}")
    gen_ico_cs = out / "GenProgrammaticIco.cs"
    gen_ico_cs.write_text(
        "public static class GenProgrammaticIco {\n"
        "    public static int Main(string[] args) {\n"
        "        SetupProgrammaticIcon.WriteMultiSizeIco(args[0]);\n"
        "        return 0;\n"
        "    }\n"
        "}\n",
        encoding="utf-8",
    )
    gen_ico_exe = out / "GenProgrammaticIco.exe"
    generated_ico = out / "setup-programmatic.ico"
    ico_build = subprocess.run(
        [
            str(csc), "/nologo", "/optimize+", "/platform:x64", "/utf8output",
            "/target:exe", "/r:System.Drawing.dll",
            f"/resource:{brand_icon_png},brand-icon.png",
            f"/out:{gen_ico_exe}",
            str(SRC / "SetupProgrammaticIcon.cs"), str(gen_ico_cs),
        ],
        capture_output=True,
    )
    if ico_build.returncode != 0:
        raise RuntimeError(f"csc failed (gen_ico):\n{(ico_build.stdout + ico_build.stderr).decode('utf-8', errors='replace')}")
    ico_run = subprocess.run([str(gen_ico_exe), str(generated_ico)], capture_output=True, text=True, timeout=30)
    require(ico_run.returncode == 0 and generated_ico.is_file() and generated_ico.stat().st_size > 200,
            f"Brand .ico generation failed: {ico_run.stdout}\n{ico_run.stderr}")

    common = [
        str(csc), "/nologo", "/optimize+", "/platform:x64", "/utf8output",
        f"/resource:{payload_zip},payload.zip",
        f"/resource:{notices_zh},third-party-notices.gz",
        f"/resource:{notices_en},third-party-notices-en.gz",
        f"/resource:{brand_icon_png},brand-icon.png",
    ] + [
        f"/r:{ref}"
        for ref in [
            "System.Windows.Forms.dll",
            "System.Drawing.dll",
            "System.Web.Extensions.dll",
            "System.IO.Compression.dll",
            "System.IO.Compression.FileSystem.dll",
        ]
    ]

    source_names = [
        "SetupLang.cs", "Engine.cs", "UpdateChecker.cs", "Diagnostics.cs", "DiagnosticEvidence.cs", "UI.cs",
        "SetupForm.cs", "SetupTheme.cs", "SetupGraphics.cs", "SetupProgrammaticIcon.cs", "SetupBrand.cs", "SetupHostTheme.cs",
        "Trial.cs", "Discovery.cs", "TargetProcesses.cs",
    ]
    sources = [SRC / n for n in source_names] + [identity_cs, asm_info_cs]
    setup_exe = out / f"{product}-{version}-Setup.exe"
    tests_exe = out / "Tests.exe"

    cmds = [
        ("setup", common + ["/target:winexe", f"/win32icon:{generated_ico}", f"/win32manifest:{app_manifest}", f"/out:{setup_exe}"] + [str(s) for s in sources]),
        ("tests", common + ["/target:exe", "/define:TEST", "/main:Tests", f"/out:{tests_exe}"] + [str(s) for s in sources + [SRC / "Tests.cs"]]),
    ]
    for label, cmd in cmds:
        r = subprocess.run(cmd, capture_output=True)
        (out / f"compile-{label}.log").write_bytes(r.stdout + r.stderr)
        if r.returncode != 0:
            raise RuntimeError(f"csc failed ({label}):\n{(r.stdout + r.stderr).decode('utf-8', errors='replace')}")

    verify_exe_win32_icon(setup_exe)

    temp_dir = Path(tempfile.mkdtemp(prefix="toolplus-v2-tests-"))
    try:
        tr = subprocess.run([str(tests_exe), str(temp_dir)], cwd=str(out), capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=300)
        (out / "tests.log").write_text(tr.stdout + tr.stderr, encoding="utf-8")
        if tr.returncode != 0:
            raise RuntimeError(f"Tests.exe failed ({tr.returncode}):\n{tr.stdout}\n{tr.stderr}")
        tests_output = tr.stdout.strip()
    finally:
        shutil.rmtree(temp_dir, ignore_errors=True)

    # Read-only CLI --discover smoke test (output kept strictly local in build-evidence.json, NEVER in public manifest)
    disc_dir = Path(tempfile.mkdtemp(prefix="toolplus-v2-disc-"))
    try:
        dr = subprocess.run([str(setup_exe), "--discover", "--output", str(disc_dir)], capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=60)
        if dr.returncode != 0:
            raise RuntimeError(f"Setup.exe --discover failed: {dr.stdout}\n{dr.stderr}")
        disc_json = json.loads(dr.stdout)
    finally:
        shutil.rmtree(disc_dir, ignore_errors=True)

    deliver.mkdir(parents=True, exist_ok=True)
    for stale_setup in deliver.glob(f"{product}-*-Setup.exe"):
        if stale_setup.name != setup_exe.name:
            stale_setup.unlink(missing_ok=True)
    deliver_exe = deliver / setup_exe.name
    shutil.copy2(setup_exe, deliver_exe)
    # L01: Export authoritative LICENSE, NOTICE, THIRD_PARTY_NOTICES.md alongside release Setup.exe
    for legal_name in ("LICENSE", "NOTICE", "THIRD_PARTY_NOTICES.md"):
        shutil.copy2(REPO / legal_name, deliver / legal_name)

    exe_sha = sha256_file(deliver_exe)
    exe_size = deliver_exe.stat().st_size

    # S01: Public manifest contains ONLY relative names, sizes, SHA-256 hashes, version, legal hashes & test summary.
    public_manifest = {
        "schema": 2,
        "created_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "release": release_label,
        "version": version,
        "file_version": file_version,
        "installer_name": deliver_exe.name,
        "installer_bytes": exe_size,
        "installer_sha256": exe_sha,
        "payload_zip_bytes": payload_zip.stat().st_size,
        "payload_zip_sha256": payload_hash,
        "profiles_count": len(manifest_profiles),
        "aliases": aliases,
        "components": pe_report,
        "legal_files": notices_meta,
        "tests_summary": tests_output.splitlines()[-1] if tests_output else "",
    }
    public_manifest_text = json.dumps(public_manifest, indent=2, ensure_ascii=False) + "\n"
    assert_sanitized_public_manifest(public_manifest_text)
    (deliver / "manifest.json").write_bytes(public_manifest_text.encode("utf-8"))

    # Generate & verify static public update feed (latest.json) from manifest.json + profiles/index.json + RELEASE_NOTES.md
    latest_json_path = deliver / "latest.json"
    generate_update_manifest.build_update_manifest(
        release_manifest_path=deliver / "manifest.json",
        profiles_index_path=index_path,
        output_path=latest_json_path,
        mirror_base_url=os.environ.get("CSPPLUS_MIRROR_BASE_URL", "").strip() or None,
        release_notes_path=REPO / "RELEASE_NOTES.md",
    )
    generate_update_manifest.verify_update_manifest(latest_json_path, deliver / "manifest.json")

    # Local private evidence (never uploaded by CI)
    local_evidence = dict(public_manifest)
    local_evidence["local_installer_path"] = str(deliver_exe)
    local_evidence["local_discover_count"] = len(disc_json.get("Targets", []))
    (out / "build-evidence.json").write_bytes((json.dumps(local_evidence, indent=2, ensure_ascii=False) + "\n").encode("utf-8"))

    # Canonical LF line endings so `sha256sum -c SHA256SUMS.txt` passes identically on Linux and Windows.
    sha256sums_text = (
        f"{exe_sha}  {deliver_exe.name}\n"
        f"{sha256_file(latest_json_path)}  latest.json\n"
        f"{sha256_file(deliver / 'LICENSE')}  LICENSE\n"
        f"{sha256_file(deliver / 'NOTICE')}  NOTICE\n"
        f"{sha256_file(deliver / 'THIRD_PARTY_NOTICES.md')}  THIRD_PARTY_NOTICES.md\n"
    )
    (deliver / "SHA256SUMS.txt").write_bytes(sha256sums_text.encode("utf-8"))

    print(json.dumps({
        "passed": True,
        "installer_name": deliver_exe.name,
        "installer_bytes": exe_size,
        "installer_sha256": exe_sha,
        "payload_zip_bytes": payload_zip.stat().st_size,
        "profiles_count": len(manifest_profiles),
        "tests_summary": public_manifest["tests_summary"],
        "public_manifest_sanitized": True,
    }, indent=2, ensure_ascii=False))


if __name__ == "__main__":
    main()
