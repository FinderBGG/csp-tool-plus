"""Clean-room build, regression test, and PE zero-upstream audit script for all 31
SmoothFilter_*.dll plugins + SmoothFilter_NativePasses.dll under cspplus-clean/filters/.

Enforces common_build_config.assert_clean_include_dirs() so banned legacy/SDK include
paths can never enter compilation.
"""
from pathlib import Path
import argparse
import hashlib
import os
import subprocess
import sys

sys.stdout.reconfigure(encoding="utf-8")

FILTERS_ROOT = Path(__file__).resolve().parent
REPO_ROOT = FILTERS_ROOT.parent
TESTS_ROOT = REPO_ROOT / "tests"
BUILD_CFG_DIR = REPO_ROOT / "build"
sys.path.insert(0, str(BUILD_CFG_DIR))
import common_build_config as cfg
import pefile

INCLUDE_DIR = cfg.INCLUDE_DIR
FILTER_COMMON_DIR = FILTERS_ROOT / "Common"
OUT_ROOT = cfg.OUT_ROOT / "filters"
DLL_OUT_DIR = OUT_ROOT / "dlls"
OBJ_ROOT = OUT_ROOT / "obj"
DLL_OUT_DIR.mkdir(parents=True, exist_ok=True)
OBJ_ROOT.mkdir(parents=True, exist_ok=True)

FXC = cfg.find_fxc()
VC = str(cfg.find_vcvars64())

COMMON_FLAGS_BASE = (
    "/nologo /utf-8 /std:c++17 /O2 /MD /EHsc /W3 /WX /sdl /permissive- "
    "/DNDEBUG /DUNICODE /D_UNICODE /D_WINDOWS /DWIN32_LEAN_AND_MEAN /DNOMINMAX "
    "/D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR=1"
)

EXT_SHADERS = [
    ("ExtCoreCS.hlsl",    "CS_BlurBox",             "ExtCS_BlurBox"),
    ("ExtCoreCS.hlsl",    "CS_Sharpen",             "ExtCS_Sharpen"),
    ("ExtCoreCS.hlsl",    "CS_UsmBlurH",            "ExtCS_UsmBlurH"),
    ("ExtCoreCS.hlsl",    "CS_UsmBlurV",            "ExtCS_UsmBlurV"),
    ("ExtCoreCS.hlsl",    "CS_MlaaDetect",          "ExtCS_MlaaDetect"),
    ("ExtCoreCS.hlsl",    "CS_MlaaBlendH",          "ExtCS_MlaaBlendH"),
    ("ExtCoreCS.hlsl",    "CS_MlaaBlendV",          "ExtCS_MlaaBlendV"),
    ("ExtCoreCS.hlsl",    "CS_PerlinNoise",         "ExtCS_PerlinNoise"),
    ("ExtCoreCS.hlsl",    "CS_MosaicPassH",         "ExtCS_MosaicPassH"),
    ("ExtCoreCS.hlsl",    "CS_MosaicPassV",         "ExtCS_MosaicPassV"),
    ("ExtCoreCS.hlsl",    "CS_MosaicApply",         "ExtCS_MosaicApply"),
    ("ExtCoreCS.hlsl",    "CS_AddNoise",            "ExtCS_AddNoise"),
    ("ExtCoreCS.hlsl",    "CS_ChromaticAberration", "ExtCS_ChromaticAberration"),
    ("ExtCoreCS.hlsl",    "CS_RetroFilm",           "ExtCS_RetroFilm"),
    ("ExtCoreCS.hlsl",    "CS_NormalMap",           "ExtCS_NormalMap"),
    ("ExtCoreCS.hlsl",    "CS_GaussBlurH",          "ExtCS_GaussBlurH"),
    ("ExtCoreCS.hlsl",    "CS_GaussBlurV",          "ExtCS_GaussBlurV"),
    ("ExtCoreCS.hlsl",    "CS_MotionBlur",          "ExtCS_MotionBlur"),
    ("ExtCorrectCS.hlsl", "CS_LineWidth",           "ExtCS_LineWidth"),
    ("ExtCorrectCS.hlsl", "CS_LineWidthThin",       "ExtCS_LineWidthThin"),
    ("ExtCorrectCS.hlsl", "CS_DustMask",            "ExtCS_DustMask"),
    ("ExtCorrectCS.hlsl", "CS_DustCclStep",         "ExtCS_DustCclStep"),
    ("ExtCorrectCS.hlsl", "CS_DustBBoxAccum",       "ExtCS_DustBBoxAccum"),
    ("ExtCorrectCS.hlsl", "CS_DustApply",           "ExtCS_DustApply"),
    ("ExtArtCS.hlsl",     "CS_PencilEdge",          "ExtCS_PencilEdge"),
    ("ExtArtCS.hlsl",     "CS_PencilHatch",         "ExtCS_PencilHatch"),
    ("ExtArtCS.hlsl",     "CS_ArtTensor",           "ExtCS_ArtTensor"),
    ("ExtArtCS.hlsl",     "CS_ArtBlurH",            "ExtCS_ArtBlurH"),
    ("ExtArtCS.hlsl",     "CS_ArtBlurV",            "ExtCS_ArtBlurV"),
    ("ExtArtCS.hlsl",     "CS_ArtBilateral",        "ExtCS_ArtBilateral"),
    ("ExtArtCS.hlsl",     "CS_ArtFDoGPerp",         "ExtCS_ArtFDoGPerp"),
    ("ExtArtCS.hlsl",     "CS_ArtFDoGTang",         "ExtCS_ArtFDoGTang"),
    ("ExtArtCS.hlsl",     "CS_ArtComposite",        "ExtCS_ArtComposite"),
]

EXT_PLUGINS = [
    ("GaussBlur",           {101: "流畅模糊", 102: "高斯模糊", 103: "模糊半径", 104: "预览"}),
    ("MotionBlur",          {101: "流畅模糊", 102: "动态模糊", 104: "模糊方向", 105: "模糊算法", 106: "前后", 107: "向前", 108: "向后", 109: "平滑", 110: "快速均值", 111: "模糊距离", 112: "模糊角度"}),
    ("Blur",                {101: "流畅模糊", 102: "模糊"}),
    ("BlurStrong",          {101: "流畅模糊", 102: "模糊（强）"}),
    ("Smoothing",           {101: "流畅模糊", 102: "平滑"}),
    ("Sharpen",             {101: "流畅锐化", 102: "锐化"}),
    ("SharpenStrong",       {101: "流畅锐化", 102: "锐化（强）"}),
    ("UnsharpMask",         {101: "流畅锐化", 102: "取消锐化蒙版", 103: "半径", 104: "强度", 105: "临界值"}),
    ("PerlinNoise",         {101: "流畅描画", 102: "柏林噪声", 103: "缩放比例", 104: "振幅", 105: "衰减", 106: "重复", 107: "偏移 X", 108: "偏移 Y"}),
    ("Mosaic",              {101: "流畅效果", 102: "马赛克", 103: "块大小"}),
    ("Noise",               {100: "流畅效果", 101: "杂色", 200: "彩色模式", 201: "彩色", 202: "灰度", 300: "杂色强度"}),
    ("ChromaticAberration", {100: "流畅效果", 101: "色差（色偏）", 200: "色差（色偏）的类型", 300: "色差（色偏）的强度", 400: "色差（色偏）的角度", 500: "色差（色偏）的中心"}),
    ("RetroFilm",           {100: "流畅效果", 101: "胶片", 800: "预设", 700: "效果类型", 300: "色差（色偏）的强度", 600: "杂色强度"}),
    ("NormalMap",           {100: "流畅效果", 101: "法线映射", 200: "强度", 300: "Y方向格式"}),
    ("AdjustLineWidth",     {101: "流畅修正线条绘制", 102: "修正线宽", 103: "处理内容", 104: "扩缩值", 105: "保留一像素的线"}),
    ("RemoveDust",          {101: "流畅修正线条绘制", 102: "清理杂点", 103: "杂点大小", 104: "模式"}),
    ("PencilDrawing",       {101: "流畅效果", 102: "铅笔画风格", 201: "显示轮廓线", 301: "显示排线", 302: "排线的粗细", 303: "排线的粗糙程度", 304: "排线的角度", 305: "以灰度生成排线"}),
    ("Artistic",            {101: "流畅效果", 102: "插画风格", 103: "处理内容", 104: "边线粗细", 112: "复位"}),
]

TRANSFORM_PLUGINS = [
    ("FishEyeCorrect", {101: "流畅变换", 102: "失真修正", 110: "失真", 111: "中心", 112: "缩放倍率"}),
    ("Panorama",       {101: "流畅变换", 102: "全景转换", 110: "失真", 111: "中心", 112: "轴的角度", 113: "缩放倍率"}),
    ("FishEyeLens",    {101: "流畅变换", 102: "鱼眼镜头", 110: "失真", 111: "半径", 112: "扁率", 113: "中心", 114: "范围", 120: "应用到全体", 121: "指定大小（使用半径、扁率）"}),
    ("Pinch",          {101: "流畅变换", 102: "拉伸", 110: "量", 111: "半径", 112: "扁率", 113: "中心", 114: "范围", 120: "应用到全体", 121: "指定大小（使用半径、扁率）"}),
    ("PolarCoord",     {101: "流畅变换", 102: "极坐标转换", 103: "变换方式", 110: "从正交坐标到极坐标", 111: "从极坐标到正交坐标", 112: "映射到球面"}),
    ("SimpleWave",     {101: "流畅变换", 102: "波", 110: "方向", 111: "振幅", 112: "波的数量"}),
    ("CurvedSurface",  {101: "流畅变换", 102: "曲面投影", 110: "量", 111: "方式", 112: "方向", 113: "中心点", 114: "范围", 115: "半径", 116: "扁率", 120: "球面", 121: "圆柱", 122: "应用到全体", 123: "指定大小（使用半径、扁率）"}),
    ("Twirl",          {101: "流畅变换", 102: "漩涡", 110: "扭曲", 111: "挤压", 112: "半径", 113: "扁率", 114: "中心", 115: "范围", 120: "应用到全体", 121: "指定大小（使用半径、扁率）"}),
    ("Wave",           {101: "流畅变换", 102: "波形", 110: "波的形状", 111: "波的数量", 112: "波长（最小值）", 113: "波长（最大值）", 114: "振幅（最小值）", 115: "振幅（最大值）", 116: "水平比例", 117: "垂直比例", 118: "区域外处理", 119: "重新生成", 120: "正弦波", 121: "三角波", 122: "矩形波", 123: "倒带", 124: "反复填充边缘颜色"}),
    ("Ripple",         {101: "流畅变换", 102: "锯齿", 110: "旋转", 111: "波的数量", 112: "中心点", 113: "范围", 114: "半径", 115: "扁率", 120: "应用到全体", 121: "指定大小（使用半径、扁率）"}),
]

STANDALONE_BLURS = [
    (
        "radial", "SmoothFilter_RadialBlur", "RadialBlurCS", None,
        ["dllmain.cpp", "RadialBlur.cpp", "RadialBlurMain.cpp"],
        "SmoothFilter_RadialBlur.rc", "radial_blur_tests.cpp",
        {101: "流畅调色", 102: "径向模糊", 103: "模糊量", 104: "模糊方向", 105: "模糊方法", 106: "模糊中心", 107: "两个方向", 108: "向外", 109: "向中心点", 110: "快速均值", 111: "平滑"},
    ),
    (
        "rotation", "SmoothFilter_RotationBlur", "RotationBlurCS", None,
        ["dllmain.cpp", "RotationBlur.cpp", "RotationBlurMain.cpp"],
        "SmoothFilter_RotationBlur.rc", "rotation_blur_tests.cpp",
        {101: "流畅调色", 102: "旋转模糊", 103: "模糊量", 104: "模糊方向", 105: "椭圆的长宽比", 106: "椭圆的斜率", 107: "椭圆的中心", 108: "顺时针旋转", 109: "逆时针旋转", 110: "两个方向"},
    ),
    (
        "lens", "SmoothFilter_LensBlur", "LensBlurCS",
        ["LensBlurPrepCS", "LensBlurSumCS", "LensBlurGatherCS", "LensBlurDownsampleCS", "LensBlurUpsampleCS"],
        ["dllmain.cpp", "LensBlur.cpp", "LensBlurMain.cpp"],
        "SmoothFilter_LensBlur.rc", "lens_blur_tests.cpp",
        {101: "流畅调色", 102: "镜头模糊", 103: "高光的形状", 104: "模糊范围", 105: "高光的圆度", 106: "高光的旋转", 107: "高光的强调", 108: "三角形", 109: "四边形", 110: "五边形", 111: "六边形", 112: "七边形", 113: "八边形"},
    ),
]

BANNED_PE_SUBSTRINGS = [
    b"CSPMOD.dll",
    b"cspmod.dll",
    b"CSPMODVP.dll",
    b"cspmodvp.dll",
    b"CSPMOD_SetStrData",
    b"CSPMOD_GetStrFromID",
    b"CSPMOD_LogDiagnostic",
    b"CSPMOD_Initialize",
    b"TriglavPlugInSDK",
    b"MMmmmoko",
    b"CatDui",
    b"nim_duilib",
    b"CELSYS_Please",
    b"Copyright (c) CELSYS",
    b"SkCanvas",
    b"Json::Value",
]


def require(cond: bool, msg: str) -> None:
    if not cond:
        raise RuntimeError(msg)


def run_batch(cmd_path: Path, commands: list[str], cwd: Path) -> None:
    cmd_path.write_text("\n".join(commands) + "\n", encoding="utf-8")
    env = dict(os.environ, VSLANG="1033")
    res = subprocess.run(
        ["cmd", "/d", "/c", str(cmd_path)],
        cwd=cwd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
    )
    out = res.stdout.decode("utf-8", errors="replace")
    (cmd_path.parent / (cmd_path.stem + ".log")).write_text(out, encoding="utf-8")
    print(out)
    if res.returncode != 0:
        raise SystemExit(f"Build failed ({cmd_path.name}): exit={res.returncode}")


def verify_filter_dll(dll_path: Path, expected_zh: dict) -> None:
    pe = pefile.PE(str(dll_path))
    exports = {e.name.decode("ascii") for e in pe.DIRECTORY_ENTRY_EXPORT.symbols if e.name}
    require("TriglavPluginCall" in exports, f"{dll_path.name}: missing TriglavPluginCall")
    found_zh = {}
    for rt in pe.DIRECTORY_ENTRY_RESOURCE.entries:
        if rt.id != 6:
            continue
        for ent in rt.directory.entries:
            bid = ent.id
            for lang in ent.directory.entries:
                if lang.id != 0x0804:
                    continue
                rva = lang.data.struct.OffsetToData
                sz = lang.data.struct.Size
                raw = pe.get_memory_mapped_image()[rva:rva + sz]
                pos = 0
                for k in range(16):
                    if pos + 2 > len(raw):
                        break
                    sl = int.from_bytes(raw[pos:pos + 2], "little")
                    pos += 2
                    s = raw[pos:pos + sl * 2].decode("utf-16le", errors="strict")
                    pos += sl * 2
                    if s:
                        found_zh[(bid - 1) * 16 + k] = s
    for sid, expected_text in expected_zh.items():
        actual_text = found_zh.get(sid)
        require(actual_text == expected_text, f"{dll_path.name} str {sid}: expected {expected_text!r}, got {actual_text!r}")
    print(f"[RC OK] {dll_path.name}: {len(found_zh)} zh-CN strings exact ({dll_path.stat().st_size} B)")


def audit_pe_clean(dll_path: Path) -> None:
    raw = dll_path.read_bytes()
    low = raw.lower()
    for pat in BANNED_PE_SUBSTRINGS:
        require(pat not in raw and pat.lower() not in low, f"{dll_path.name}: banned ASCII substring {pat!r} found!")
        u16 = pat.decode("ascii").encode("utf-16le")
        require(u16 not in raw, f"{dll_path.name}: banned UTF-16 substring {pat!r} found!")
        u16_low = pat.decode("ascii").lower().encode("utf-16le")
        require(u16_low not in raw.lower(), f"{dll_path.name}: banned case-folded UTF-16 substring {pat!r} found!")

    pe = pefile.PE(str(dll_path))
    imports = {e.dll.decode("ascii").lower() for e in pe.DIRECTORY_ENTRY_IMPORT}
    for banned_imp in ("cspmod.dll", "cspmodvp.dll", "csppluscore.dll"):
        require(banned_imp not in imports, f"{dll_path.name}: forbidden static import {banned_imp}!")
    if hasattr(pe, "DIRECTORY_ENTRY_EXPORT") and pe.DIRECTORY_ENTRY_EXPORT:
        for sym in pe.DIRECTORY_ENTRY_EXPORT.symbols:
            if sym.name:
                nm = sym.name.decode("ascii", errors="ignore")
                require(not nm.startswith("SDL_"), f"{dll_path.name}: banned SDL export {nm}!")
    # Check UDM 4.0.5 CRT gate if msvcp140.dll is imported
    for e in pe.DIRECTORY_ENTRY_IMPORT:
        if e.dll.decode("ascii").lower() == "msvcp140.dll":
            fns = {imp.name.decode("ascii") for imp in e.imports if imp.name}
            if "_Mtx_lock" in fns:
                require("_Mtx_init_in_situ" in fns, f"{dll_path.name}: missing _Mtx_init_in_situ for UDM 4.0.5 CRT!")


def build_extended() -> None:
    root = FILTERS_ROOT / "SmoothFilter_Extended"
    common = root / "Common"
    obj_dir = OBJ_ROOT / "extended"
    obj_dir.mkdir(parents=True, exist_ok=True)
    inc_flags = " ".join(cfg.assert_clean_include_dirs([obj_dir, common, FILTER_COMMON_DIR, INCLUDE_DIR]))
    flags = f"{COMMON_FLAGS_BASE} /DSMOOTHEXT_ENABLE_BATCH2 {inc_flags}"
    shared_cpps = [
        common / "D3D11Graphic.cpp",
        common / "Texture.cpp",
        common / "ExtGpuContext.cpp",
        common / "ExtFilterCore.cpp",
        common / "ExtPluginEntry.cpp",
        common / "dllmain.cpp",
    ]
    shared_objs = [obj_dir / (p.stem + ".obj") for p in shared_cpps]
    q = lambda paths: " ".join(f'"{p}"' for p in paths)

    cmds = ["@echo off", f'call "{VC}" >nul']
    for hlsl, entry, vn in EXT_SHADERS:
        cmds += [
            f'"{FXC}" /nologo /O3 /T cs_5_0 /E {entry} /Vn {vn} /Fh "{obj_dir / (vn + ".h")}" "{common / hlsl}"',
            "if errorlevel 1 exit /b 1",
        ]
    cmds += [
        f'cl {flags} /c /Fo"{obj_dir.as_posix()}/" {q(shared_cpps)}',
        "if errorlevel 1 exit /b 1",
    ]
    for name, _ in EXT_PLUGINS:
        pdir = root / "Plugins" / name
        res_file = obj_dir / f"{name}.res"
        spec_obj = obj_dir / f"{name}_spec.obj"
        dll_out = DLL_OUT_DIR / f"SmoothFilter_{name}.dll"
        cmds += [
            f'rc /nologo /c 65001 /fo "{res_file}" "{pdir / f"SmoothFilter_{name}.rc"}"',
            "if errorlevel 1 exit /b 1",
            f'cl {flags} /c /Fo"{spec_obj}" "{pdir / "PluginSpec.cpp"}"',
            "if errorlevel 1 exit /b 1",
            f'link /nologo /DLL /INCREMENTAL:NO /OUT:"{dll_out}" {q(shared_objs)} "{spec_obj}" "{res_file}" user32.lib d3d11.lib dxgi.lib',
            "if errorlevel 1 exit /b 1",
        ]

    # Build (and optionally run) clean-room Gauss + Motion GPU regression test
    gm_exe = obj_dir / "tests_gauss_motion_gpu.exe"
    gm_objs = [obj_dir / "D3D11Graphic.obj", obj_dir / "Texture.obj", obj_dir / "ExtGpuContext.obj"]
    gm_flags = flags.replace("/DNDEBUG", "/UNDEBUG")
    cmds += [
        f'cl {gm_flags} "{FILTERS_ROOT / "tests_gauss_motion_gpu.cpp"}" {q(gm_objs)} /Fe:"{gm_exe}" /link /INCREMENTAL:NO user32.lib d3d11.lib dxgi.lib',
        "if errorlevel 1 exit /b 1",
    ]
    if RUN_GPU_TESTS:
        cmds += [
            f'"{gm_exe}"',
            "if errorlevel 1 exit /b 1",
        ]
    run_batch(obj_dir / "build_extended.cmd", cmds, obj_dir)
    for name, expected_zh in EXT_PLUGINS:
        dll = DLL_OUT_DIR / f"SmoothFilter_{name}.dll"
        verify_filter_dll(dll, expected_zh)
        audit_pe_clean(dll)


def build_transform() -> None:
    root = FILTERS_ROOT / "SmoothFilter_Transform"
    common = root / "Common"
    obj_dir = OBJ_ROOT / "transform"
    obj_dir.mkdir(parents=True, exist_ok=True)
    inc_flags = " ".join(cfg.assert_clean_include_dirs([obj_dir, common, FILTER_COMMON_DIR, INCLUDE_DIR]))
    flags = f"{COMMON_FLAGS_BASE} {inc_flags}"
    shared_cpps = [
        common / "D3D11Graphic.cpp",
        common / "Texture.cpp",
        common / "TransformGpuContext.cpp",
        common / "TransformFilterCore.cpp",
        common / "TransformPluginEntry.cpp",
        common / "dllmain.cpp",
    ]
    shared_objs = [obj_dir / (p.stem + ".obj") for p in shared_cpps]
    q = lambda paths: " ".join(f'"{p}"' for p in paths)

    cmds = [
        "@echo off",
        f'call "{VC}" >nul',
        f'"{FXC}" /nologo /O3 /T cs_5_0 /E main /Vn TransformCS /Fh "{obj_dir / "TransformCS.h"}" "{common / "TransformCS.hlsl"}"',
        "if errorlevel 1 exit /b 1",
        f'cl {flags} /c /Fo"{obj_dir.as_posix()}/" {q(shared_cpps)}',
        "if errorlevel 1 exit /b 1",
    ]
    for name, _ in TRANSFORM_PLUGINS:
        pdir = root / "Plugins" / name
        res_file = obj_dir / f"{name}.res"
        spec_obj = obj_dir / f"{name}_spec.obj"
        dll_out = DLL_OUT_DIR / f"SmoothFilter_{name}.dll"
        cmds += [
            f'rc /nologo /c 65001 /fo "{res_file}" "{pdir / f"SmoothFilter_{name}.rc"}"',
            "if errorlevel 1 exit /b 1",
            f'cl {flags} /c /Fo"{spec_obj}" "{pdir / "PluginSpec.cpp"}"',
            "if errorlevel 1 exit /b 1",
            f'link /nologo /DLL /INCREMENTAL:NO /OUT:"{dll_out}" {q(shared_objs)} "{spec_obj}" "{res_file}" user32.lib d3d11.lib dxgi.lib',
            "if errorlevel 1 exit /b 1",
        ]
    run_batch(obj_dir / "build_transform.cmd", cmds, obj_dir)
    for name, expected_zh in TRANSFORM_PLUGINS:
        dll = DLL_OUT_DIR / f"SmoothFilter_{name}.dll"
        verify_filter_dll(dll, expected_zh)
        audit_pe_clean(dll)


def build_standalone_blurs() -> None:
    q = lambda paths: " ".join(f'"{p}"' for p in paths)
    for short, src_dir, shader_name, extra_shaders, dll_sources, rc_file, test_cpp, expected_zh in STANDALONE_BLURS:
        root = FILTERS_ROOT / src_dir
        obj_dir = OBJ_ROOT / short
        obj_dir.mkdir(parents=True, exist_ok=True)
        inc_flags = " ".join(cfg.assert_clean_include_dirs([obj_dir, root, FILTER_COMMON_DIR, INCLUDE_DIR]))
        flags = f"{COMMON_FLAGS_BASE} {inc_flags}"
        ctx_prefix = shader_name[:-2]
        graphics = [root / "Graphic" / f for f in ["D3D11Graphic.cpp", "Texture.cpp", f"{ctx_prefix}Context.cpp"]]
        dll_out = DLL_OUT_DIR / f"{src_dir}.dll"
        test_exe = obj_dir / f"{short}_tests.exe"
        shaders = list(extra_shaders) if extra_shaders else [shader_name]

        cmds = ["@echo off", f'call "{VC}" >nul']
        for sh in shaders:
            cmds += [
                f'"{FXC}" /nologo /O3 /T cs_5_0 /E main /Vn {sh} /Fh "{obj_dir / (sh + ".h")}" "{root / "Graphic" / (sh + ".hlsl")}"',
                "if errorlevel 1 exit /b 1",
            ]
        test_flags = flags.replace("/DNDEBUG", "/UNDEBUG")
        cmds += [
            f'rc /nologo /c 65001 /I"{root}" /fo "{obj_dir / "filter.res"}" "{root / rc_file}"',
            "if errorlevel 1 exit /b 1",
            f'cl {flags} /LD {q([root / s for s in dll_sources] + graphics)} "{obj_dir / "filter.res"}" /Fe:"{dll_out}" /link /INCREMENTAL:NO user32.lib d3d11.lib dxgi.lib',
            "if errorlevel 1 exit /b 1",
            f'cl {test_flags} /DTriglavPlugInChar=char "{TESTS_ROOT / test_cpp}" {q(graphics)} /Fe:"{test_exe}" /link /INCREMENTAL:NO user32.lib d3d11.lib dxgi.lib',
            "if errorlevel 1 exit /b 1",
        ]
        if RUN_GPU_TESTS:
            cmds += [
                f'"{test_exe}"',
                "if errorlevel 1 exit /b 1",
            ]
        run_batch(obj_dir / f"build_{short}.cmd", cmds, obj_dir)
        verify_filter_dll(dll_out, expected_zh)
        audit_pe_clean(dll_out)


def build_native_passes() -> None:
    root = FILTERS_ROOT / "SmoothFilter_NativePasses"
    obj_dir = OBJ_ROOT / "native_passes"
    obj_dir.mkdir(parents=True, exist_ok=True)
    inc_flags = " ".join(cfg.assert_clean_include_dirs([obj_dir, root, FILTER_COMMON_DIR, INCLUDE_DIR]))

    shaders = [
        ("NativeFilterPassCS.hlsl", "CS_ColorFilter",         "NP_CS_ColorFilter"),
        ("NativeFilterPassCS.hlsl", "CS_GaussH",              "NP_CS_GaussH"),
        ("NativeFilterPassCS.hlsl", "CS_GaussV",              "NP_CS_GaussV"),
        ("NativeFilterPassCS.hlsl", "CS_MotionBlur",          "NP_CS_MotionBlur"),
        ("NativeFilterPassCS.hlsl", "CS_RadialBlur",          "NP_CS_RadialBlur"),
        ("NativeFilterPassCS.hlsl", "CS_LensBlurPrep",        "NP_CS_LensBlurPrep"),
        ("NativeFilterPassCS.hlsl", "CS_LensBlurGather",      "NP_CS_LensBlurGather"),
        ("NativeFilterPassCS.hlsl", "CS_ChromaticAberration", "NP_CS_ChromaticAberration"),
        ("NativeFilterPassCS.hlsl", "CS_RetroFilm",           "NP_CS_RetroFilm"),
        ("NativeFilterPassCS.hlsl", "CS_Noise",               "NP_CS_Noise"),
        ("NativeFilterPassCS.hlsl", "CS_ArtTensor",           "NP_CS_ArtTensor"),
        ("NativeFilterPassCS.hlsl", "CS_ArtBlurH",            "NP_CS_ArtBlurH"),
        ("NativeFilterPassCS.hlsl", "CS_ArtBlurV",            "NP_CS_ArtBlurV"),
        ("NativeFilterPassCS.hlsl", "CS_ArtBilateral",        "NP_CS_ArtBilateral"),
        ("NativeFilterPassCS.hlsl", "CS_ArtFDoGPerp",         "NP_CS_ArtFDoGPerp"),
        ("NativeFilterPassCS.hlsl", "CS_ArtFDoGTang",         "NP_CS_ArtFDoGTang"),
        ("NativeFilterPassCS.hlsl", "CS_ArtComposite",        "NP_CS_ArtComposite"),
        ("NativeFilterPassCS.hlsl", "CS_DrawExtract",         "NP_CS_DrawExtract"),
        ("NativeFilterPassCS.hlsl", "CS_Crystalize",          "NP_CS_Crystalize"),
        ("NativeFilterPassCS.hlsl", "CS_DropShadow",          "NP_CS_DropShadow"),
        ("NativeFilterPassCS.hlsl", "CS_GlowBright",          "NP_CS_GlowBright"),
        ("NativeFilterPassCS.hlsl", "CS_GlowComposite",       "NP_CS_GlowComposite"),
        ("NativeFilterPassCS.hlsl", "CS_InflateHeight",       "NP_CS_InflateHeight"),
        ("NativeFilterPassCS.hlsl", "CS_InflateShade",        "NP_CS_InflateShade"),
    ]
    dll_out = DLL_OUT_DIR / "SmoothFilter_NativePasses.dll"
    lib_out = obj_dir / "SmoothFilter_NativePasses.lib"
    test_exe = obj_dir / "native_passes_tests.exe"

    cmds = ["@echo off", f'call "{VC}" >nul']
    for hlsl, entry, vn in shaders:
        cmds += [
            f'"{FXC}" /nologo /O3 /T cs_5_0 /E {entry} /Vn {vn} /Fh "{obj_dir / (vn + ".h")}" "{root / hlsl}"',
            "if errorlevel 1 exit /b 1",
        ]
    np_flags = (
        "/nologo /utf-8 /std:c++20 /O2 /MD /EHsc /W3 /permissive- "
        "/DNDEBUG /DUNICODE /D_UNICODE /D_WINDOWS /DWIN32_LEAN_AND_MEAN /DNOMINMAX "
        f"/D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR=1 {inc_flags}"
    )
    np_test_flags = np_flags.replace("/DNDEBUG", "/UNDEBUG")
    cmds += [
        f'cl {np_flags} /LD "{root / "NativeFilterPassGpu.cpp"}" /Fo"{obj_dir / "NativeFilterPassGpu.obj"}" /link /INCREMENTAL:NO /OUT:"{dll_out}" /IMPLIB:"{lib_out}" d3d11.lib',
        "if errorlevel 1 exit /b 1",
        f'cl {np_test_flags} "{root / "native_passes_tests.cpp"}" /Fo"{obj_dir / "native_passes_tests.obj"}" /Fe:"{test_exe}" /link /INCREMENTAL:NO "{lib_out}"',
        "if errorlevel 1 exit /b 1",
    ]
    if RUN_GPU_TESTS:
        cmds += [
            f'set "PATH={DLL_OUT_DIR};%PATH%"',
            f'"{test_exe}"',
            "if errorlevel 1 exit /b 1",
        ]
        sys32 = Path(os.environ.get("SystemRoot", r"C:\Windows")) / "System32"
        has_debug_layer = (sys32 / "d3d11_3SDKLayers.dll").is_file() or (sys32 / "d3d11sdklayers.dll").is_file()
        if has_debug_layer:
            cmds += [
                'set "CSPPLUS_D3D11_DEBUG=1"',
                'set "CSPPLUS_D3D11_DEBUG_REQUIRED=1"',
                f'"{test_exe}"',
                "if errorlevel 1 exit /b 1",
                'set "CSPPLUS_D3D11_DEBUG="',
                'set "CSPPLUS_D3D11_DEBUG_REQUIRED="',
            ]
    run_batch(obj_dir / "build_native_passes.cmd", cmds, obj_dir)
    audit_pe_clean(dll_out)
    print(f"[AUDIT OK] {dll_out.name} ({dll_out.stat().st_size} B)")


RUN_GPU_TESTS = True


def build_s03_filter_client_test() -> None:
    """S03[Filters] regression harness: verifies canonical path match, V2 export checks,
    live GetInitStatusV1 ABI/phase/mandatory-flag policy checks, and impostor rejection."""
    obj_dir = OBJ_ROOT / "s03_filter_client"
    valid_dir = obj_dir / "valid_host"
    wrong_dir = obj_dir / "wrong_host"
    badexp_dir = obj_dir / "bad_exports_host"
    badabi_dir = obj_dir / "bad_abi_host"
    for d in (obj_dir, valid_dir, wrong_dir, badexp_dir, badabi_dir):
        d.mkdir(parents=True, exist_ok=True)

    valid_c = obj_dir / "mock_valid_core.c"
    valid_c.write_text(
        '#include <stdbool.h>\n'
        '#include <string.h>\n'
        '#include "CspPlusExports.h"\n'
        'static CspPlusInitStatusV1 g_status = {\n'
        '    (uint32_t)sizeof(CspPlusInitStatusV1),\n'
        '    CSPPLUS_INIT_STATUS_ABI_V1,\n'
        '    CSPPLUS_INIT_PHASE_READY,\n'
        '    CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS,\n'
        '    3u, 3u, 2u, 2u, "ready"\n'
        '};\n'
        'static int g_returnOk = 1;\n'
        '__declspec(dllexport) void MockCore_SetStatus(\n'
        '    uint32_t structSize, uint32_t abiVersion, uint32_t phase, uint32_t flags,\n'
        '    uint32_t reqT, uint32_t reqS, uint32_t optT, uint32_t optS, int returnOk)\n'
        '{\n'
        '    memset(&g_status, 0, sizeof(g_status));\n'
        '    g_status.structSize = structSize;\n'
        '    g_status.abiVersion = abiVersion;\n'
        '    g_status.phase = phase;\n'
        '    g_status.flags = flags;\n'
        '    g_status.requiredTotal = reqT;\n'
        '    g_status.requiredSucceeded = reqS;\n'
        '    g_status.optionalTotal = optT;\n'
        '    g_status.optionalSucceeded = optS;\n'
        '    g_returnOk = returnOk;\n'
        '}\n'
        '__declspec(dllexport) void CSPPlus_NotifySmoothFilterLoaded(const char* n) { (void)n; }\n'
        '__declspec(dllexport) int  CSPPlus_IsFilterPreviewEnabled(void) { return 1; }\n'
        '__declspec(dllexport) void CSPPlus_LogDiagnostic(const char* m) { (void)m; }\n'
        '__declspec(dllexport) bool CSPPlus_GetInitStatusV1(CspPlusInitStatusV1* s) {\n'
        '    if (!s || !g_returnOk) return false;\n'
        '    *s = g_status;\n'
        '    return true;\n'
        '}\n',
        encoding="utf-8",
    )
    badexp_c = obj_dir / "mock_badexp_core.c"
    badexp_c.write_text(
        '__declspec(dllexport) void CSPPlus_NotifySmoothFilterLoaded(const char* n) { (void)n; }\n'
        '__declspec(dllexport) int  CSPPlus_IsFilterPreviewEnabled(void) { return 1; }\n'
        '__declspec(dllexport) void CSPPlus_LogDiagnostic(const char* m) { (void)m; }\n',
        encoding="utf-8",
    )
    badabi_c = obj_dir / "mock_badabi_core.c"
    badabi_c.write_text(
        '#include <stdbool.h>\n'
        '#include <string.h>\n'
        '#include "CspPlusExports.h"\n'
        '__declspec(dllexport) void CSPPlus_NotifySmoothFilterLoaded(const char* n) { (void)n; }\n'
        '__declspec(dllexport) int  CSPPlus_IsFilterPreviewEnabled(void) { return 1; }\n'
        '__declspec(dllexport) void CSPPlus_LogDiagnostic(const char* m) { (void)m; }\n'
        '__declspec(dllexport) bool CSPPlus_GetInitStatusV1(CspPlusInitStatusV1* s) {\n'
        '    if (!s) return false;\n'
        '    memset(s, 0, sizeof(*s));\n'
        '    s->structSize = (uint32_t)sizeof(CspPlusInitStatusV1);\n'
        '    s->abiVersion = CSPPLUS_INIT_STATUS_ABI_V1 + 1u;\n'
        '    s->phase = CSPPLUS_INIT_PHASE_READY;\n'
        '    s->flags = CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS;\n'
        '    return true;\n'
        '}\n',
        encoding="utf-8",
    )

    inc_flags = " ".join(cfg.assert_clean_include_dirs([FILTER_COMMON_DIR, INCLUDE_DIR, TESTS_ROOT]))
    mock_inc = f'/utf-8 /DCSPPLUS_CORE_EXPORTS /I"{INCLUDE_DIR}"'
    test_flags = (
        "/nologo /utf-8 /std:c++20 /O2 /MD /EHsc /W3 /permissive- "
        "/UNDEBUG /DUNICODE /D_UNICODE /D_WINDOWS /DWIN32_LEAN_AND_MEAN /DNOMINMAX "
        f"/D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR=1 {inc_flags}"
    )
    test_exe = obj_dir / "filter_client_s03_tests.exe"
    cmds = [
        "@echo off",
        f'call "{VC}" >nul',
        f'cl /nologo /O2 /MD /LD {mock_inc} "{valid_c}" /Fe:"{valid_dir / "CSPPlusCore.dll"}" /link /INCREMENTAL:NO',
        "if errorlevel 1 exit /b 1",
        f'cl /nologo /O2 /MD /LD {mock_inc} "{valid_c}" /Fe:"{wrong_dir / "CSPPlusCore.dll"}" /link /INCREMENTAL:NO',
        "if errorlevel 1 exit /b 1",
        f'cl /nologo /O2 /MD /LD "{badexp_c}" /Fe:"{badexp_dir / "CSPPlusCore.dll"}" /link /INCREMENTAL:NO',
        "if errorlevel 1 exit /b 1",
        f'cl /nologo /O2 /MD /LD {mock_inc} "{badabi_c}" /Fe:"{badabi_dir / "CSPPlusCore.dll"}" /link /INCREMENTAL:NO',
        "if errorlevel 1 exit /b 1",
        f'cl {test_flags} "{TESTS_ROOT / "filter_client_s03_tests.cpp"}" /Fe:"{test_exe}" /link /INCREMENTAL:NO',
        "if errorlevel 1 exit /b 1",
        f'"{test_exe}" "{valid_dir}" "{wrong_dir}" "{badexp_dir}" "{badabi_dir}"',
        "if errorlevel 1 exit /b 1",
    ]
    run_batch(obj_dir / "build_s03_test.cmd", cmds, obj_dir)


def main() -> None:
    global RUN_GPU_TESTS
    ap = argparse.ArgumentParser()
    ap.add_argument("--skip-gpu-tests", action="store_true", help="Compile GPU tests without running them (for headless CI)")
    args = ap.parse_args()
    RUN_GPU_TESTS = not args.skip_gpu_tests

    build_s03_filter_client_test()
    build_extended()
    build_transform()
    build_standalone_blurs()
    build_native_passes()

    all_dlls = sorted(DLL_OUT_DIR.glob("SmoothFilter_*.dll"))
    require(len(all_dlls) == 32, f"Expected 32 DLLs (31 plugins + NativePasses), got {len(all_dlls)}")
    lines = []
    for p in all_dlls:
        h = hashlib.sha256(p.read_bytes()).hexdigest().upper()
        lines.append(f"{h}  {p.name}  ({p.stat().st_size} B)")
    (DLL_OUT_DIR / "SHA256SUMS.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"\n[ALL GREEN] Built, tested, and PE-audited all 32 clean-room filter DLLs -> {DLL_OUT_DIR}")


if __name__ == "__main__":
    main()
