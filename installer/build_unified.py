"""Build unified multi-version Tool PLUS Setup.exe (Profile v2 + built-in BrushLab).

Consumes read-only staged DLLs and merged work/profiles/ without modifying
any C++ source, staged DLLs, backup directories, or live host directories.
"""
from pathlib import Path
import argparse
import datetime
import gzip
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

SRC = Path(__file__).resolve().parent
REPO = SRC.parent

sys.path.insert(0, str(REPO / "build"))
import common_build_config as cfg
import pefile


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


FROZEN_CORE_EXPORTS_20 = {
    "CSPPlus_Initialize",
    "CSPPlus_AbortInitialization",
    "CSPPlus_CommitInitialization",
    "CSPPlus_GetHostProfileV2",
    "CSPPlus_IsStageBlockedBySafeMode",
    "CSPPlus_NotifyStageEnter",
    "CSPPlus_MarkStartupHealthy",
    "CSPPlus_GetBrushBridgeV1",
    "CSPMOD_GetBrushBridgeV1",
    "CSPPlus_NotifySmoothFilterLoaded",
    "CSPPlus_IsFilterPreviewEnabled",
    "CSPPlus_LogDiagnostic",
    "CSPPlus_GetActiveSai2PaintMode",
    "CSPPlus_QuerySai2BrushStateV2",
    "CSPPlus_QuerySai2BrushStateV3",
    "CSPPlus_QuerySai2DefocusStateV1",
    "CSPPlus_SetBrushLabGpuActive",
    "CSPPlus_TryCpuSai2StrokeToLayer",
    "CSPPlus_PostApplyCpuNormTrans",
    "CSPPlus_NotifySai2StrokeEnd",
}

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
)


def pe_audit_components(dll_map: dict[str, Path]) -> dict:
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

        assert not forwarders, f"{rel} has forbidden export forwarders: {forwarders[:5]}"
        assert not any(e.startswith("SDL_") for e in exports), f"{rel} exports forbidden SDL_* symbols"
        for bad_imp in ("cspmod.dll", "cspmodvp.dll", "sdl3.dll"):
            assert bad_imp not in imports, f"{rel} statically imports forbidden {bad_imp}"
        for pat in BANNED_PE_RESIDUALS:
            assert pat not in raw, f"{rel} contains banned ASCII residual {pat!r}"
            assert pat.decode("ascii").encode("utf-16le") not in raw, f"{rel} contains banned UTF-16LE residual {pat!r}"

        exports_by_dll[rel] = exports
        imports_by_dll[rel] = imports
        report[rel] = {
            "source": str(path),
            "bytes": len(raw),
            "sha256": sha256_bytes(raw),
            "import_dlls": sorted(imports.keys()),
            "exports_count": len(exports),
        }

    # Gate 1: CSPPlusCore.dll exact 20 frozen exports, < 4 MB, VirtualProtectEx + OpenProcess, UDM CRT safe
    core_path = dll_map["CSPPlusCore.dll"]
    assert core_path.stat().st_size < 4 * 1024 * 1024, f"CSPPlusCore.dll exceeds 4 MB budget"
    assert exports_by_dll["CSPPlusCore.dll"] == FROZEN_CORE_EXPORTS_20, "CSPPlusCore.dll export table mismatch"
    core_k32 = set(imports_by_dll["CSPPlusCore.dll"].get("kernel32.dll", []))
    assert "VirtualProtectEx" in core_k32 and "OpenProcess" in core_k32, "CSPPlusCore.dll missing VirtualProtectEx/OpenProcess"
    core_msvcp = set(imports_by_dll["CSPPlusCore.dll"].get("msvcp140.dll", []))
    if "_Mtx_lock" in core_msvcp:
        assert "_Mtx_init_in_situ" in core_msvcp, "CSPPlusCore.dll missing _Mtx_init_in_situ (UDM CRT gate)"

    # Gate 2: AA_CSPPlusLoader.dll < 64 KB, exact 1 export TriglavPluginCall, 0 core/msvcp imports
    loader_path = dll_map["PlugIn/PAINT/AA_CSPPlusLoader.dll"]
    assert loader_path.stat().st_size < 64 * 1024, "AA_CSPPlusLoader.dll exceeds 64 KB budget"
    assert exports_by_dll["PlugIn/PAINT/AA_CSPPlusLoader.dll"] == {"TriglavPluginCall"}, "AA_CSPPlusLoader.dll export mismatch"
    loader_imp = imports_by_dll["PlugIn/PAINT/AA_CSPPlusLoader.dll"]
    assert "csppluscore.dll" not in loader_imp and "msvcp140.dll" not in loader_imp, f"AA_CSPPlusLoader.dll forbidden import: {sorted(loader_imp)}"

    # Gate 3: CSP_BrushLab.dll has 0 core/CSPMOD imports, _Mtx_init_in_situ, VirtualProtectEx/OpenProcess
    bl_imp = imports_by_dll["PlugIn/PAINT/CSP_BrushLab.dll"]
    assert not any("cspmod" in d or "csppluscore" in d for d in bl_imp), f"CSP_BrushLab.dll unexpected core import: {list(bl_imp)}"
    assert "_Mtx_init_in_situ" in set(bl_imp.get("msvcp140.dll", [])), "CSP_BrushLab.dll missing _Mtx_init_in_situ (UDM CRT gate)"
    bl_k32 = set(bl_imp.get("kernel32.dll", []))
    assert "VirtualProtectEx" in bl_k32 and "OpenProcess" in bl_k32, "CSP_BrushLab.dll missing VirtualProtectEx/OpenProcess"
    for exp in ("TriglavPluginCall", "CSPBrushLab_OpenPanelV1"):
        assert exp in exports_by_dll["PlugIn/PAINT/CSP_BrushLab.dll"], f"CSP_BrushLab.dll missing export {exp}"

    # Gate 4: SmoothFilter_NativePasses.dll exports NativePasses_Execute, 0 core import, UDM CRT safe
    assert "NativePasses_Execute" in exports_by_dll["SmoothFilter_NativePasses.dll"], "Missing NativePasses_Execute"
    assert "csppluscore.dll" not in imports_by_dll["SmoothFilter_NativePasses.dll"]
    np_msvcp = set(imports_by_dll["SmoothFilter_NativePasses.dll"].get("msvcp140.dll", []))
    if "_Mtx_lock" in np_msvcp:
        assert "_Mtx_init_in_situ" in np_msvcp

    # Gate 5: All 31 SmoothFilter_* plugins export TriglavPluginCall, 0 core import, UDM CRT safe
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
            assert "_Mtx_init_in_situ" in msvcp, f"{rel} uses _Mtx_lock without _Mtx_init_in_situ"
        if udm_msvcp_exports is not None and msvcp:
            miss = sorted(msvcp - udm_msvcp_exports)
            assert not miss, f"{rel} imports symbols missing in UDM old msvcp140.dll: {miss}"
        if rel.startswith("PlugIn/PAINT/SmoothFilter_"):
            assert "TriglavPluginCall" in exports_by_dll[rel], f"{rel} missing TriglavPluginCall"
            assert "csppluscore.dll" not in imp, f"{rel} statically imports CSPPlusCore.dll"

    return report


def pick_newest_file(*candidates: Path) -> Path:
    existing = [p for p in candidates if p.is_file()]
    assert existing, f"None of candidate files exist: {candidates}"
    return max(existing, key=lambda p: p.stat().st_mtime)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--version", default="26w51c", help="Snapshot version (YYwWWa)")
    parser.add_argument("--out-dir", type=Path, default=cfg.OUT_ROOT / "installer-work")
    parser.add_argument("--deliver-dir", type=Path, default=cfg.OUT_ROOT / "release")
    args = parser.parse_args()

    version = args.version
    m = re.fullmatch(r"(\d{2})w(\d{2})([a-z])", version)
    if not m:
        parser.error("Version must use YYwWWa format (e.g. 26w50c)")
    file_version = f"{int(m[1])}.{int(m[2])}.{ord(m[3]) - ord('a') + 1}.0"

    out = args.out_dir.resolve()
    out.mkdir(parents=True, exist_ok=True)
    deliver = args.deliver_dir.resolve()

    # Authoritative read-only clean zero-upstream DLL inputs (built inside repo out/)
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
    assert len(smooth_dlls) == 31, f"Expected exactly 31 clean smooth filter DLLs in {clean_filters_dir}, got {len(smooth_dlls)}"
    for sf in smooth_dlls:
        assert sf.name.lower() != "smoothfilter_replacecolor.dll", "Retired ReplaceColor filter must not be packaged"
        dll_sources[f"PlugIn/PAINT/{sf.name}"] = sf

    for rel, path in dll_sources.items():
        assert path.is_file(), f"Missing staged component {rel}: {path}"

    pe_report = pe_audit_components(dll_sources)

    profiles_dir = REPO / "profiles"
    index_path = profiles_dir / "index.json"
    assert index_path.is_file(), f"Missing profiles index: {index_path}"
    index_bytes = index_path.read_bytes()
    index_doc = json.loads(index_bytes.decode("utf-8"))
    assert index_doc["schemaVersion"] == 2 and index_doc["pluginAbiVersion"] == 2
    assert len(index_doc["profiles"]) >= 4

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
        assert pfile.is_file(), f"Missing profile JSON: {pfile}"
        pbytes = pfile.read_bytes()
        psha = sha256_bytes(pbytes)
        assert psha == entry["fileSha256"].lower(), f"Profile SHA mismatch vs index.json: {pfile}"
        assert entry["crossChannelCollisions"] == 0, f"Collisions detected in {pfile}"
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

    # Deduplicate identical binary payloads via Aliases (e.g., AAload.dll == SmoothFilter_GaussBlur.dll)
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

    # Verify payload.zip round-trip
    with zipfile.ZipFile(payload_zip, "r") as zf:
        assert zf.testzip() is None
        expanded = {n: zf.read(n) for n in zf.namelist()}
        for k, target in aliases.items():
            expanded[k] = expanded[target]
        for rel, h in manifest_files.items():
            assert sha256_bytes(expanded[rel]) == h
        assert sha256_bytes(expanded["profiles/index.json"]) == manifest["ProfilesIndexHash"]
        for p in manifest_profiles.values():
            assert sha256_bytes(expanded[p["ProfileFile"]]) == p["ProfileHash"]

    payload_hash = sha256_file(payload_zip)
    icon = SRC / "assets/unified-setup.ico"
    notices = SRC / "assets/third-party-notices.gz"
    assert icon.is_file() and notices.is_file(), "Missing icon or notices asset"
    notices_text = gzip.decompress(notices.read_bytes()).decode("utf-8")
    assert "MinHook" in notices_text and "Tsuda Kageyu" in notices_text, "third-party-notices.gz must include MinHook BSD-2-Clause"
    assert "ok_color" in notices_text and "Ottosson" in notices_text, "third-party-notices.gz must include ok_color.h MIT"
    for bad_notice in ("MM" + "mmmoko", "Sk" + "ia", "dui" + "lib", "SD" + "L3", "Cx" + "Image", "TriglavPlug" + "InSDK"):
        assert bad_notice.lower() not in notices_text.lower(), f"third-party-notices.gz contains banned legacy reference: {bad_notice}"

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
                "IconResource": "setup.ico",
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
        '[assembly: AssemblyDescription("Unified multi-version CSP & UDM plugin installer (Profile v2 + BrushLab)")]\n'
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
    </windowsSettings>
  </application>
</assembly>
''',
        encoding="utf-8",
    )

    csc = cfg.find_csc()
    assert csc.is_file(), f"Missing csc.exe: {csc}"

    common = [
        str(csc), "/nologo", "/optimize+", "/platform:x64", "/utf8output",
        f"/resource:{payload_zip},payload.zip",
        f"/resource:{notices},third-party-notices.gz",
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
        "Engine.cs", "Diagnostics.cs", "DiagnosticEvidence.cs", "UI.cs",
        "SetupForm.cs", "SetupTheme.cs", "SetupGraphics.cs", "SetupBrand.cs", "SetupHostTheme.cs",
        "Trial.cs", "Discovery.cs", "TargetProcesses.cs",
    ]
    sources = [SRC / n for n in source_names] + [identity_cs, asm_info_cs]
    setup_exe = out / f"{product}-{version}-Setup.exe"
    tests_exe = out / "Tests.exe"

    cmds = [
        ("setup", common + ["/target:winexe", f"/win32manifest:{app_manifest}", f"/win32icon:{icon}", f"/out:{setup_exe}"] + [str(s) for s in sources]),
        ("tests", common + ["/target:exe", "/define:TEST", "/main:Tests", f"/win32icon:{icon}", f"/out:{tests_exe}"] + [str(s) for s in sources + [SRC / "Tests.cs"]]),
    ]
    for label, cmd in cmds:
        r = subprocess.run(cmd, capture_output=True)
        (out / f"compile-{label}.log").write_bytes(r.stdout + r.stderr)
        if r.returncode != 0:
            raise RuntimeError(f"csc failed ({label}):\n{(r.stdout + r.stderr).decode('utf-8', errors='replace')}")

    # Execute automated test suite in isolated temp directory
    temp_dir = Path(tempfile.mkdtemp(prefix="toolplus-v2-tests-"))
    try:
        tr = subprocess.run([str(tests_exe), str(temp_dir)], cwd=str(out), capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=180)
        (out / "tests.log").write_text(tr.stdout + tr.stderr, encoding="utf-8")
        if tr.returncode != 0:
            raise RuntimeError(f"Tests.exe failed ({tr.returncode}):\n{tr.stdout}\n{tr.stderr}")
        tests_output = tr.stdout.strip()
    finally:
        shutil.rmtree(temp_dir, ignore_errors=True)

    # Also verify built Setup.exe CLI --discover read-only smoke test
    disc_dir = Path(tempfile.mkdtemp(prefix="toolplus-v2-disc-"))
    try:
        dr = subprocess.run([str(setup_exe), "--discover", "--output", str(disc_dir)], capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=60)
        if dr.returncode != 0:
            raise RuntimeError(f"Setup.exe --discover failed: {dr.stdout}\n{dr.stderr}")
        disc_json = json.loads(dr.stdout)
    finally:
        shutil.rmtree(disc_dir, ignore_errors=True)

    # Export deliverables
    deliver.mkdir(parents=True, exist_ok=True)
    deliver_exe = deliver / setup_exe.name
    shutil.copy2(setup_exe, deliver_exe)
    exe_sha = sha256_file(deliver_exe)
    exe_size = deliver_exe.stat().st_size

    evidence = {
        "created_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "release": release_label,
        "version": version,
        "file_version": file_version,
        "installer_path": str(deliver_exe),
        "installer_bytes": exe_size,
        "installer_sha256": exe_sha,
        "payload_zip_bytes": payload_zip.stat().st_size,
        "payload_zip_sha256": payload_hash,
        "aliases": aliases,
        "archive_entries": sorted(contents.keys()),
        "pe_audit": pe_report,
        "embedded_manifest": manifest,
        "tests_summary": tests_output.splitlines()[-1] if tests_output else "",
        "discover_targets_found": [t["Path"] for t in disc_json.get("Targets", [])],
    }
    (out / "build-evidence.json").write_text(json.dumps(evidence, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    (deliver / "manifest.json").write_text(json.dumps(evidence, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    (deliver / "SHA256SUMS.txt").write_text(f"{exe_sha}  {deliver_exe.name}\n", encoding="utf-8")

    print(json.dumps({
        "passed": True,
        "installer": str(deliver_exe),
        "installer_bytes": exe_size,
        "installer_sha256": exe_sha,
        "payload_zip_bytes": payload_zip.stat().st_size,
        "aliases": aliases,
        "profiles_count": len(manifest_profiles),
        "tests_summary": evidence["tests_summary"],
        "discover_targets_found": evidence["discover_targets_found"],
    }, indent=2, ensure_ascii=False))


if __name__ == "__main__":
    main()
