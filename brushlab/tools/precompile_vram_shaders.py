"""Offline DXBC shader precompiler for BrushLab VramDabDevice (all 23 CS_5_0 compute shaders).

Generates VramDabShaderBytecode.gen.h with content-addressed 64-bit FNV-1a hashes of the exact
merged HLSL source + entry point + macro definitions. At runtime, VramDabDevice verifies the hash
and calls CreateComputeShader directly (~1 ms) with automatic runtime D3DCompile fallback on miss.

B09: By default writes exclusively to out/brushlab/generated/VramDabShaderBytecode.gen.h
(plus a SHA-256 input-digest cache manifest) so clean and read-only source-tree builds never
modify tracked files under brushlab/. Pass --update-tracked explicitly only when intentionally
refreshing brushlab/VramDabShaderBytecode.gen.h in version control.
"""
from __future__ import annotations

import argparse
import ctypes
import hashlib
import json
import re
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
REPO_ROOT = ROOT.parent
SHADER_H = ROOT / "VramDabShader.h"
TRACKED_OUT_H = ROOT / "VramDabShaderBytecode.gen.h"
DEFAULT_OUT_H = REPO_ROOT / "out" / "brushlab" / "generated" / "VramDabShaderBytecode.gen.h"

D3DCOMPILE_OPTIMIZATION_LEVEL3 = 1 << 15


class D3D_SHADER_MACRO(ctypes.Structure):
    _fields_ = [("Name", ctypes.c_char_p), ("Definition", ctypes.c_char_p)]


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def get_module_path_and_sha256(dll_handle: int) -> tuple[str, str]:
    buf = ctypes.create_unicode_buffer(1024)
    n = ctypes.windll.kernel32.GetModuleFileNameW(ctypes.c_void_p(dll_handle), buf, len(buf))
    if n > 0:
        p = Path(buf.value)
        if p.is_file():
            return str(p), sha256_file(p)
    return "d3dcompiler_47.dll", "unknown"


def fnv1a64(data: bytes, h: int = 0xCBF29CE484222325) -> int:
    for b in data:
        h ^= b
        h = (h * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


def compute_shader_hash(name: str, entry: str, macros: list[tuple[str, str]], src: bytes) -> int:
    h = 0xCBF29CE484222325
    h = fnv1a64(name.encode("utf-8") + b"\x00", h)
    h = fnv1a64(entry.encode("utf-8") + b"\x00", h)
    for k, v in macros:
        h = fnv1a64(k.encode("utf-8") + b"=" + v.encode("utf-8") + b"\x00", h)
    h = fnv1a64(b"\xFF", h)
    h = fnv1a64(src, h)
    return h


def parse_raw_literals(text: str) -> dict[str, str]:
    out: dict[str, str] = {}
    decl_pat = re.compile(r'char\s+(\w+)\[\]\s*=\s*')
    lit_pat = re.compile(r'\s*R"([A-Za-z0-9_]*)\((.*?)\)\1"', re.S)
    pos = 0
    while True:
        m = decl_pat.search(text, pos)
        if not m:
            break
        name = m.group(1)
        cur = m.end()
        parts: list[str] = []
        while True:
            lm = lit_pat.match(text, cur)
            if not lm:
                break
            parts.append(lm.group(2))
            cur = lm.end()
        if parts:
            out[name] = "".join(parts)
        pos = cur
    return out


def blob_bytes(blob_ptr: ctypes.c_void_p) -> bytes:
    vt = ctypes.cast(blob_ptr, ctypes.POINTER(ctypes.POINTER(ctypes.c_void_p))).contents
    get_ptr = ctypes.WINFUNCTYPE(ctypes.c_void_p, ctypes.c_void_p)(vt[3])
    get_sz = ctypes.WINFUNCTYPE(ctypes.c_size_t, ctypes.c_void_p)(vt[4])
    release = ctypes.WINFUNCTYPE(ctypes.c_ulong, ctypes.c_void_p)(vt[2])
    ptr = get_ptr(blob_ptr)
    sz = get_sz(blob_ptr)
    data = ctypes.string_at(ptr, sz)
    release(blob_ptr)
    return data


def compile_hlsl(d3d_compile, name: str, entry: str, macros: list[tuple[str, str]], src: bytes) -> bytes:
    mac_arr = None
    if macros:
        arr_t = D3D_SHADER_MACRO * (len(macros) + 1)
        mac_arr = arr_t()
        for i, (k, v) in enumerate(macros):
            mac_arr[i].Name = k.encode("ascii")
            mac_arr[i].Definition = v.encode("ascii")
        mac_arr[len(macros)].Name = None
        mac_arr[len(macros)].Definition = None
    code = ctypes.c_void_p()
    err = ctypes.c_void_p()
    hr = d3d_compile(
        src,
        len(src),
        name.encode("ascii"),
        ctypes.byref(mac_arr[0]) if mac_arr is not None else None,
        None,
        entry.encode("ascii"),
        b"cs_5_0",
        D3DCOMPILE_OPTIMIZATION_LEVEL3,
        0,
        ctypes.byref(code),
        ctypes.byref(err),
    )
    err_msg = blob_bytes(err).decode("utf-8", "replace").strip() if err.value else ""
    if hr < 0 or not code.value:
        raise RuntimeError(f"D3DCompile failed for {name} (entry={entry}, hr={hr & 0xffffffff:#x}):\n{err_msg}")
    return blob_bytes(code)


def build_specs(shader_h: Path) -> list[tuple[str, str, list[tuple[str, str]], str]]:
    raw_text = shader_h.read_text(encoding="utf-8")
    raw = parse_raw_literals(raw_text)

    def req(k: str) -> str:
        if k not in raw:
            raise KeyError(f"Missing raw HLSL literal '{k}' in {shader_h}")
        return raw[k]

    colorMix = req("colorMixSelfMixHlslHelper")
    paper = req("paperTexHlslHelper")
    nat = req("naturalMediaHlslHelpers")
    norm = req("strokeCompositeNormTransHlslHelper")

    # Exact byte-for-byte mirror of VramDabDevice.h concatenation rules!
    return [
        ("VramClearTile", "main", [], req("clearTileShaderText")),
        ("VramUpdateColorMixTip", "main", [], colorMix + "\n" + req("updateColorMixTipShaderText")),
        ("VramAccRows", "main", [], colorMix + "\n" + req("accumulateRowsShaderText")),
        ("VramAccDab2D", "main", [], colorMix + "\n" + paper + "\n" + req("accumulateDab2DShaderText")),
        ("VramAccMultiDab2D", "main", [], colorMix + "\n" + paper + "\n" + req("accumulateMultiDab2DShaderText")),
        ("VramAccMultiDab2DMip", "main", [], colorMix + "\n" + paper + "\n" + req("accumulateMultiDab2DMipShaderText")),
        ("VramMip0", "main", [], req("buildTipMip0ShaderText")),
        ("VramMipDownH", "main", [], req("downsampleTipMipHShaderText")),
        ("VramMipDownV", "main", [], req("downsampleTipMipVShaderText")),
        ("VramAccDab2DMip", "main", [], colorMix + "\n" + paper + "\n" + req("accumulateDab2DMipShaderText")),
        ("VramClearWetTile", "main", [], req("clearWetTileShaderText")),
        ("VramAccWetM3", "main", [], paper + "\n" + nat + req("accumulateWetM3ShaderPart1") + req("accumulateWetM3ShaderPart2")),
        ("VramAccWetM1", "main", [], nat + "\n" + paper + "\n" + req("accumulateWetM1ShaderText")),
        ("VramBlurGenCarry", "main", [], req("blurGenCarryShaderText")),
        ("VramBlurSpatialH512", "mainFast", [("BLUR_H_MAX", "512"), ("TG_N", "128"), ("SCAN_STEPS", "7")], req("blurGenSpatialHShaderText")),
        ("VramBlurSpatialH1024", "mainFast", [("BLUR_H_MAX", "1024"), ("TG_N", "128"), ("SCAN_STEPS", "7")], req("blurGenSpatialHShaderText")),
        ("VramBlurSpatialH2048", "mainFast", [("BLUR_H_MAX", "2048"), ("TG_N", "128"), ("SCAN_STEPS", "7")], req("blurGenSpatialHShaderText")),
        ("VramBlurSpatialVChunkSum", "mainVChunkSum16", [], req("blurGenSpatialVChunkSumShaderText")),
        ("VramBlurSpatialVChunkBox", "mainVChunkBox", [], req("blurGenSpatialVShaderText")),
        ("VramCompositeStrokeToLayer", "main", [], colorMix + "\n" + norm + "\n" + req("strokeCompositeShaderText")),
        ("VramAccWetM2", "main", [], paper + "\n" + nat + req("accumulateWetM2ShaderPart1") + req("accumulateWetM2ShaderPart2") + req("accumulateWetM2ShaderPart3")),
        ("VramUpdateColorMixReservoir", "main", [], colorMix + "\n" + req("updateColorMixReservoirShaderText")),
        ("VramLiquifyWarpBilinear", "main", [], req("liquifyWarpBilinearShaderText")),
    ]


def compute_hlsl_input_digest(
    specs: list[tuple[str, str, list[tuple[str, str]], str]],
    shader_h_sha256: str,
    script_sha256: str,
    compiler_sha256: str,
) -> tuple[str, str]:
    hlsl_h = hashlib.sha256()
    for name, entry, macros, src_str in specs:
        hlsl_h.update(name.encode("utf-8") + b"\x00" + entry.encode("utf-8") + b"\x00")
        for k, v in macros:
            hlsl_h.update(k.encode("utf-8") + b"=" + v.encode("utf-8") + b"\x00")
        hlsl_h.update(b"\xFF" + src_str.encode("utf-8") + b"\xFE")
    hlsl_digest = hlsl_h.hexdigest()
    combined = hashlib.sha256(
        f"hlsl={hlsl_digest}\nshader_h={shader_h_sha256}\nscript={script_sha256}\ncompiler={compiler_sha256}\n".encode("utf-8")
    ).hexdigest()
    return hlsl_digest, combined


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    ap = argparse.ArgumentParser(description="Precompile BrushLab VramDabDevice HLSL compute shaders to DXBC header.")
    ap.add_argument(
        "--out",
        type=Path,
        default=None,
        help=f"Output header path (default: {DEFAULT_OUT_H})",
    )
    ap.add_argument(
        "--manifest",
        type=Path,
        default=None,
        help="Optional JSON cache manifest path (default: <out>.manifest.json alongside --out)",
    )
    ap.add_argument(
        "--shader-header",
        type=Path,
        default=SHADER_H,
        help=f"Input HLSL header path (default: {SHADER_H})",
    )
    ap.add_argument(
        "--update-tracked",
        action="store_true",
        help="Explicitly write to tracked brushlab/VramDabShaderBytecode.gen.h in the source tree.",
    )
    ap.add_argument(
        "--force",
        action="store_true",
        help="Force DXBC recompilation even if the input-digest cache manifest matches.",
    )
    return ap.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    t0 = time.perf_counter()
    args = parse_args(argv)

    if args.update_tracked and args.out is not None:
        raise ValueError("Cannot combine --update-tracked with --out; specify one target.")
    out_h = TRACKED_OUT_H if args.update_tracked else (args.out.resolve() if args.out is not None else DEFAULT_OUT_H)
    manifest_path = args.manifest.resolve() if args.manifest is not None else out_h.with_suffix(".manifest.json")
    shader_h = args.shader_header.resolve()

    if not shader_h.is_file():
        raise FileNotFoundError(f"Missing HLSL source header: {shader_h}")

    specs = build_specs(shader_h)
    shader_h_sha256 = sha256_file(shader_h)
    script_sha256 = sha256_file(Path(__file__).resolve())

    d3d = ctypes.WinDLL("d3dcompiler_47.dll")
    compiler_path, compiler_sha256 = get_module_path_and_sha256(d3d._handle)
    hlsl_digest, combined_digest = compute_hlsl_input_digest(specs, shader_h_sha256, script_sha256, compiler_sha256)

    # Cache hit check: verify both input digest and generated output file digest.
    if not args.force and not args.update_tracked and out_h.is_file() and manifest_path.is_file():
        try:
            cached = json.loads(manifest_path.read_text(encoding="utf-8"))
            if (
                cached.get("combined_input_sha256") == combined_digest
                and cached.get("hlsl_input_sha256") == hlsl_digest
                and cached.get("shader_count") == len(specs)
                and cached.get("output_sha256") == sha256_file(out_h)
            ):
                print(
                    f"[dxbc] cache hit: {out_h} | hlsl_input_sha256={hlsl_digest} | "
                    f"output_sha256={cached['output_sha256']} | shaders={len(specs)} (source tree untouched)"
                )
                return 0
        except Exception:
            pass

    d3d_compile = d3d.D3DCompile
    d3d_compile.argtypes = [
        ctypes.c_char_p,
        ctypes.c_size_t,
        ctypes.c_char_p,
        ctypes.c_void_p,
        ctypes.c_void_p,
        ctypes.c_char_p,
        ctypes.c_char_p,
        ctypes.c_uint,
        ctypes.c_uint,
        ctypes.POINTER(ctypes.c_void_p),
        ctypes.POINTER(ctypes.c_void_p),
    ]
    d3d_compile.restype = ctypes.c_long

    compiled: list[tuple[str, int, bytes]] = []
    total_bytes = 0
    for name, entry, macros, src_str in specs:
        src_bytes = src_str.encode("utf-8")
        h = compute_shader_hash(name, entry, macros, src_bytes)
        t_s = time.perf_counter()
        dxbc = compile_hlsl(d3d_compile, name, entry, macros, src_bytes)
        dt_ms = (time.perf_counter() - t_s) * 1000.0
        compiled.append((name, h, dxbc))
        total_bytes += len(dxbc)
        print(f"  [dxbc] {name:28s} hash=0x{h:016x} size={len(dxbc):6d} B  ({dt_ms:6.1f} ms)")

    lines: list[str] = [
        "#pragma once",
        "// AUTO-GENERATED by tools/precompile_vram_shaders.py — DO NOT EDIT MANUALLY.",
        f"// Content-addressed CS_5_0 DXBC bytecode cache for all {len(compiled)} VramDabDevice compute shaders.",
        f"// HLSL Input SHA-256: {hlsl_digest}",
        "#include <cstddef>",
        "#include <cstdint>",
        "#include <cstring>",
        "",
        "namespace BrushLabVram {",
        "",
        "struct PrecompiledShaderEntry {",
        "    const char* name;",
        "    uint64_t sourceHash;",
        "    const uint8_t* data;",
        "    size_t size;",
        "};",
        "",
    ]

    for name, h, dxbc in compiled:
        lines.append(f"alignas(4) inline constexpr uint8_t kDxbc_{name}[{len(dxbc)}] = {{")
        for off in range(0, len(dxbc), 16):
            chunk = dxbc[off : off + 16]
            lines.append("    " + ", ".join(f"0x{b:02x}u" for b in chunk) + ",")
        lines.append("};")
        lines.append("")

    lines.append(f"inline constexpr PrecompiledShaderEntry kPrecompiledShaders[{len(compiled)}] = {{")
    for name, h, dxbc in compiled:
        lines.append(f'    {{"{name}", 0x{h:016x}ULL, kDxbc_{name}, sizeof(kDxbc_{name})}},')
    lines.append("};")
    lines.append("")
    lines.append("inline uint64_t ComputeShaderSourceHash(const char* name, const char* entry,")
    lines.append("                                        const D3D_SHADER_MACRO* macros,")
    lines.append("                                        const char* src, size_t len) noexcept {")
    lines.append("    auto fnv = [](uint64_t h, const void* ptr, size_t n) noexcept -> uint64_t {")
    lines.append("        const auto* p = static_cast<const uint8_t*>(ptr);")
    lines.append("        for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 0x100000001B3ULL; }")
    lines.append("        return h;")
    lines.append("    };")
    lines.append("    uint64_t h = 0xCBF29CE484222325ULL;")
    lines.append("    if (name) h = fnv(h, name, std::strlen(name) + 1u);")
    lines.append("    else { const uint8_t z = 0; h = fnv(h, &z, 1u); }")
    lines.append("    if (entry) h = fnv(h, entry, std::strlen(entry) + 1u);")
    lines.append("    else { const uint8_t z = 0; h = fnv(h, &z, 1u); }")
    lines.append("    if (macros) {")
    lines.append("        for (const auto* m = macros; m->Name != nullptr; ++m) {")
    lines.append("            h = fnv(h, m->Name, std::strlen(m->Name));")
    lines.append("            const uint8_t eq = '=';")
    lines.append("            h = fnv(h, &eq, 1u);")
    lines.append("            if (m->Definition) h = fnv(h, m->Definition, std::strlen(m->Definition));")
    lines.append("            const uint8_t z = 0;")
    lines.append("            h = fnv(h, &z, 1u);")
    lines.append("        }")
    lines.append("    }")
    lines.append("    const uint8_t sep = 0xFFu;")
    lines.append("    h = fnv(h, &sep, 1u);")
    lines.append("    if (src && len) h = fnv(h, src, len);")
    lines.append("    return h;")
    lines.append("}")
    lines.append("")
    lines.append("inline bool FindPrecompiledShaderDxbc(const char* name, uint64_t sourceHash,")
    lines.append("                                      const void*& outData, size_t& outSize) noexcept {")
    lines.append("    if (!name) return false;")
    lines.append("    for (const auto& e : kPrecompiledShaders) {")
    lines.append("        if (e.sourceHash == sourceHash && std::strcmp(e.name, name) == 0) {")
    lines.append("            outData = e.data;")
    lines.append("            outSize = e.size;")
    lines.append("            return true;")
    lines.append("        }")
    lines.append("    }")
    lines.append("    return false;")
    lines.append("}")
    lines.append("")
    lines.append("} // namespace BrushLabVram")
    lines.append("")

    out_h.parent.mkdir(parents=True, exist_ok=True)
    with out_h.open("w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines))
    out_sha = sha256_file(out_h)

    if not args.update_tracked:
        manifest_path.parent.mkdir(parents=True, exist_ok=True)
        manifest_obj = {
            "schema": 1,
            "output_path": str(out_h),
            "output_sha256": out_sha,
            "shader_header": str(shader_h),
            "shader_header_sha256": shader_h_sha256,
            "script_sha256": script_sha256,
            "hlsl_input_sha256": hlsl_digest,
            "combined_input_sha256": combined_digest,
            "d3dcompiler_path": compiler_path,
            "d3dcompiler_sha256": compiler_sha256,
            "shader_count": len(compiled),
            "total_dxbc_bytes": total_bytes,
            "shaders": [
                {"name": name, "sourceHash": f"0x{h:016x}", "size": len(dxbc)}
                for name, h, dxbc in compiled
            ],
        }
        with manifest_path.open("w", encoding="utf-8", newline="\n") as mf:
            json.dump(manifest_obj, mf, indent=2)
            mf.write("\n")

    print(
        f"[dxbc] Wrote {out_h}: {len(compiled)} shaders, {total_bytes:,} B DXBC | "
        f"hlsl_input_sha256={hlsl_digest} | output_sha256={out_sha} in {time.perf_counter()-t0:.2f}s"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
