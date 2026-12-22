# CSP Tool PLUS（清漆层）

[English](README.md) | **简体中文**

[兼容性、安全与恢复](#兼容性安全与恢复) · [系统要求](#系统要求) · [软件架构](#软件架构) · [验证范围与已知限制](#验证范围与已知限制) · [从源码构建](#从源码构建windows-x64) · [问题反馈与安全](#问题反馈与安全) · [许可证与第三方声明](#许可证与第三方声明)

**CSP Tool PLUS（清漆层）** 是一套面向兼容 Windows x64 绘图宿主程序的独立、非官方性能与体验增强插件套件及事务型安装器。它通过经过 SHA-256 精确核验的兼容性配置档案（Profile v2）与运行期字节守卫机制，在受支持的宿主进程中安全启用各项扩展功能。

> **免责声明**：CSP Tool PLUS 为独立非官方开源项目，与任何宿主软件厂商均无隶属、背书或赞助关系。本仓库不包含任何宿主程序可执行文件，也不依赖第三方界面框架。

---

## 兼容性、安全与恢复

### 1. 安装前安全流程

1. **保存所有打开的作品并完全退出目标宿主程序。**
2. **先执行只读兼容性检查**：
   - 图形界面：运行 `CSP Tool PLUS-<version>-Setup.exe`，选择目标宿主 `.exe`，点击 **检查兼容性**。
   - 命令行：`Setup.exe --check --json "<宿主主程序路径>"`
3. **先在作品副本上试画验证**（包含保存、关闭并重新打开工程），确认稳定后再用于正式生产项目。

### 2. 实测支持的宿主版本与兼容性匹配

以下 **标准未加壳 Windows x64** 宿主版本已经过实机验证并内置完整 Profile v2 配置（不含加壳版）：

| 宿主软件 | 实测支持版本（标准未加壳） | 架构 |
| --- | --- | --- |
| **CLIP STUDIO PAINT** | `5.2.1` | Windows x64 |
| **CLIP STUDIO PAINT** | `5.2.0` | Windows x64 |
| **CLIP STUDIO PAINT** | `5.1.5` | Windows x64 |
| **优动漫 PAINT PRO（UDM PRO）** | `4.0.5` | Windows x64 |

> **说明**：以上列表仅涵盖标准未加壳版本（不包含加壳版）。实际能否安装仍以安装器对目标主程序的 SHA-256 精确核验结果为准。

- **主程序 SHA-256 精确匹配**：兼容性严格依据目标主程序可执行文件的 SHA-256 摘要，与内置 Profile v2 配置清单（`profiles/index.json`）逐位比对。即使版本号与上表一致，地区版、加壳版或经修改的二进制哈希仍可能不同，请始终以安装器 **检查兼容性** 的实测结果为准（安装器界面仅简洁提示“支持”或“不支持”）。
- **未适配宿主默认拦截保护**：若所选主程序的 SHA-256 未命中内置 Profile，**安装器默认阻止安装且不改动任何文件**（图形界面显示“不支持”，仅在用户显式确认后才允许实验性试用；命令行默认返回退出码 `1` 与 `outcome: "BlockedUnsupported"`，除非显式传入 `--allow-unsupported-trial`）。
- **分模块运行期字节守卫**：即便在已适配宿主上，各模块启动时仍会逐项校验代码与数据字节守卫；如检测到偏移或签名不匹配，或触发连续崩溃保护（CrashGuard SafeMode），该模块会自动停用或安全降级，不影响其余模块与宿主稳定性。

### 3. 启动验证、试用观察窗口与恢复路径

- **启动与稳定观察窗口**：安装或升级完成后，请在 **15 分钟** 内启动宿主程序并保持运行至少 **10 秒**，以完成自动启动验证：
  - 若宿主写入了版本与代次匹配的 `ready`（或可选模块干净降级时的 `degraded`）回执并稳定运行满 **10 秒**，验证通过（`verified` / `verified_degraded`）。
  - 若宿主已上报 `ready` 并在 10 秒内正常退出（包括两次轮询之间完成完整启停），安装器记录为 `exited_early_retry`，**不会**将用户快速手动关闭误判为崩溃。
  - 若宿主初始化失败（`failed`）或在未产生 `ready`/`degraded` 回执的情况下退出（且未发生瞬态回执文件锁冲突），`TrialMonitor` 会在宿主退出后自动回滚至先前的可用状态。
  - 若 **2 小时** 观察窗口超时仍未完成验证，或后台守护进程因重启/断电而中断，安装器将在下次检查时识别超时或丢失状态（`expired_unverified` / `pendingActionRequired: true`），并在图形界面与命令行提供三项明确恢复操作：
    - **继续监视**：`Setup.exe --resume-monitor "<宿主主程序路径>"`（重新启动 2 小时验证监视，不改动备份）
    - **确认保留**：`Setup.exe --confirm-keep "<宿主主程序路径>"`（清除待确认提示，同时保留卸载备份）
    - **还原 / 回滚**：`Setup.exe --restore-trial "<宿主主程序路径>"`（升级场景回滚到上一版本，全新安装场景执行干净卸载）

### 4. 数据影响、备份机制与维护流程区分

- **单事务原子升级**：覆盖旧版安装采用单事务日志（`CSPPlus-pending.json`），在清理历史残留文件的同时，先使用同一解析器校验新回执后再提交。若文件替换或提交前阶段失败，安装器自动回滚至原先可用的 DLL 与安装回执（`CSPPlus-install.json`）；若新回执已提交但后续清理阶段失败，则明确报告 `committed_post_error`，绝不谎报回滚。
- **原始基线完整保留**：安装前宿主原有文件保存在 `<HostDir>\CSPPlus-backups\` 中，并采用短槽位命名（`b-<id>/fNNN.bak`）避免触发 Windows `MAX_PATH` 限制。覆盖本地改动过的文件时，既完整保留最初基线以供卸载还原，又将本地改动单独归档；若关键基线备份缺失或损坏，升级会立即中止且不删除任何文件。
- **保留用户配置**：个人配置（`CSPMOD-Idle.ini`）、备份与诊断日志在升级和卸载过程中均会被保留。
- **全局双语界面（跟随系统 / 简体中文 / English）**：
  - 安装器与宿主内插件界面均原生支持简体中文与英文，默认自动匹配系统/宿主语言。
  - 在宿主内打开 **清漆层 → 工具设置 → 全局开关**（或 **CSP Tool PLUS → Tool Settings → Global Switches**），可通过底部 **界面语言 / Language** 下拉框实时切换并预览，点击“确定”持久化到 `CSPMOD-Idle.ini` 的 `[UI] Language`，同步作用于工具设置、关于、检查更新、画笔浮窗与菜单。
- **五种明确区分的维护与更新流程**：
  - **兼容性检查（只读）**：`Setup.exe --check --json "<宿主主程序路径>"` — 核验主程序 SHA-256（`hostSha256`）、目录写权限、VC++ 运行库以及待处理/失联监视器状态，绝不修改任何文件。
  - **中断事务恢复（`CSPPlus-pending.json`）**：若安装或卸载过程中遭遇崩溃或断电，请关闭宿主后重新运行安装或卸载，安装器会自动续接或回滚 `CSPPlus-pending.json`。
  - **常规卸载**：关闭宿主后在图形界面点击 **卸载**，或执行 `Setup.exe --uninstall "<宿主主程序路径>"`，还原安装前基线并移除受管插件文件。
  - **超时 / 失联监视器恢复**：通过 `--resume-monitor`、`--confirm-keep`、`--restore-trial`（或检查兼容性后的图形界面恢复弹窗）处理。
  - **手动检查更新（零遥测）**：
    - **安装器检查更新**：在安装器界面点击 **更新**，或执行 `Setup.exe --check-update [--json] [<可选宿主主程序路径>]`，通过静态 HTTPS 清单（`latest.json`）检查新版本并在本地比对宿主哈希支持状态（不上传任何宿主哈希或设备信息），支持一键下载并校验官方安装包 SHA-256。
    - **宿主内菜单（`清漆层 → 检查更新(U)...`）**：采用与启动器/安装器一致的圆角深浅双色弹窗风格，仅在手动点击时触发（启动与后台定时绝不联网），动态加载 System32 `winhttp.dll` 并强制 TLS 1.2/1.3 与官方域名白名单，仅在默认浏览器打开经校验的官方 GitHub Releases 页面（绝不在宿主绘图进程内下载或执行任何二进制文件）。
- **权限分离**：向受保护目录（如 `Program Files`）安装时，安装器会先提示再请求 UAC 提权；提权安装完成后会尝试以标准用户（中等完整性）权限启动宿主，若无法降权则拒绝静默以管理员身份拉起宿主。

---

## 系统要求

### 终端用户运行要求

| 项目 | 详细要求 | 缺失时的表现 |
| --- | --- | --- |
| **操作系统** | Windows 10 / 11 x64 | 不支持 32 位 Windows 或非 Windows 系统 |
| **Visual C++ 运行库 (x64)** | Microsoft Visual C++ 2015–2022 Redistributable (x64) — 提供 `vcruntime140.dll`、`vcruntime140_1.dll`、`msvcp140.dll`（所有原生 DLL 均开启 `_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR=1` 以兼容旧版 `msvcp140.dll` ABI） | 安装器会主动检测缺失运行库并提示；请在启动宿主前安装微软官方 x64 VC++ 运行库 |
| **.NET Framework** | .NET Framework 4.x（Windows 10 / 11 内置） | 运行 `Setup.exe` 所需 |
| **Direct3D 11 显卡（按子系统可选）** | 建议配备支持硬件 D3D11 的显卡以启用计算着色器加速 | 详见下方各子系统 GPU / 软件回退表 |

#### 各子系统 GPU 与软件 / CPU 回退说明

| 子系统 | 硬件 D3D11 GPU | 软件（WARP）或无独显环境 |
| --- | --- | --- |
| **引导器与核心 Hook（`AA_CSPPlusLoader.dll`、`CSPPlusCore.dll`）** | 无需 GPU（纯 CPU / Win32） | 完整支持 |
| **原生界面（`WorkTimeSettings`、`CspPlusMenu`、`UpdateChecker`、OKLab 弹窗）** | Direct2D 硬件/软件渲染目标 | 自动回退至 Direct2D 软件/WARP 或 GDI 渲染 |
| **笔刷引擎（`CSP_BrushLab.dll`）** | D3D11 计算着色器 VRAM 瓦片池 + 湿混色合成管线 | 缺少 D3D11 或设备故障时自动回退至多核 CPU / 宿主原生 CPU 路径 |
| **31 项流畅滤镜（`SmoothFilter_*.dll`、`SmoothFilter_NativePasses.dll`）** | D3D11 HLSL 计算着色器 | 视具体滤镜通道回退至 WARP 软件 D3D11 或 CPU（速度明显慢于硬件 GPU） |
| **流畅变形 GPU 预览** | D3D11 实时预览管线 | D3D11 初始化失败时自动回退宿主原生渲染 |

### 开发者源码构建依赖

从源码完整构建还需要：

- **Visual Studio 2022+**（或 Build Tools），勾选 **使用 C++ 的桌面开发**（`cl.exe`、`ml64.exe`、`link.exe`、`rc.exe`）
- **Windows 10 / 11 SDK**（提供用于编译 HLSL 计算着色器的 `fxc.exe`）
- **.NET Framework 4.x**（Windows 内置 `csc.exe`）
- **Python 3.10+** 及哈希锁定的构建依赖（`requirements-release.txt`；`requirements.txt` 为未锁哈希的开发范围）：

```powershell
python -m pip install --require-hashes -r requirements-release.txt
```

若干净环境中缺少 Python 依赖，`build_all.py` 会在预检阶段立即失败并在 `out/build_all_report.json` 中记录 `overall_passed: false`。硬件 GPU 测试需要本机具备 Direct3D 11 硬件适配器；无 GPU 的 CI 或软件图形环境请传入 `--skip-gpu-tests`（报告中会明确将 GPU 套件记为 `SKIPPED`）。

---

## 软件架构

- **`AA_CSPPlusLoader.dll`**（`loader/`，纯 C11）：按字母序优先加载的极简引导器（`moduleKind = 0`，不增加任何多余滤镜菜单项），加载前严格校验规范路径 `<HostDir>\CSPPlusCore.dll`，执行两阶段握手（`CSPPlus_Initialize` -> `CSPPlus_CommitInitializationV2` / `CSPPlus_GetInitStatusV1` / `CSPPlus_AbortInitialization`），并原子刷盘写入含进程创建时间戳的启动回执（`ready` / `degraded` / `failed`）。
- **`CSPPlusCore.dll`**（`core/`、`ui/`、`modules/`）：统一自研原生核心，包含 Profile v2 校验、运行期字节守卫、面向加壳宿主的 `VirtualProtectEx` 兼容层、带 CrashGuard SafeMode 的事务型 Hook/Patch 引擎、全局双语引擎（`UiLanguage`）、启动器风格手动检查更新弹窗、原生 Win32 + Direct2D 界面、V-HSV 色彩空间、`ColorMix` 混合模式增强、流畅调色实时预览、流畅变形、智能翻转、历史记录过滤、隐藏滚动条、画笔快捷浮窗、导航器增强、窄搜索框浮窗、自定义图层描述排列、缩时摄影自定义导出与应用后期组。
- **`CSP_BrushLab.dll`**（`brushlab/`）：独立隔离的 D3D11 计算着色器 + 多核 CPU 笔刷管线、VRAM 瓦片池、湿混色 GPU 合成器、笔尖轮廓光标与数位笔/鼠标桥接（对 `CSPPlusCore.dll` 零静态导入）。
- **31 项流畅滤镜 + `SmoothFilter_NativePasses.dll`**（`filters/`）：基于纯 C 洁净室 ABI 头文件 `include/TriglavAbi.h` 编译的 HLSL 计算着色器滤镜。
- **统一安装器**（`installer/`）：单文件 `.NET Framework 4.x` WinForms/CLI 安装器，支持中英双语、Per-Monitor V2 多 DPI 防裁切、单事务原子升级、默认脱敏诊断报告（`--report`）、机器可读 `--json` 输出与 `TrialMonitor` 自动恢复。

### 仓库目录结构

```text
include/          共享 C/C++ 契约头文件（CspPlusCoreApi.h、CspPlusExports.h、CspPlusVersion.h、TriglavAbi.h、HostProfileV2.h）
loader/           AA_CSPPlusLoader.dll（纯 C11）与引导器握手/路径安全测试
core/             核心服务、UiLanguage、UpdateChecker、Profile v2 加载器、VHSV 与伴生模块
ui/               原生 Win32/D2D 工具设置、菜单与关于弹窗
modules/          功能子模块（brush_bridge、transform、color_preview、timelapse、effects_batch、custom_adj、tonal_hooks、color_mix）
filters/          31 项 SmoothFilter_* 滤镜与 SmoothFilter_NativePasses（HLSL + D3D11）
brushlab/         CSP_BrushLab.dll GPU/CPU 笔刷引擎与 test_inventory.json
installer/        统一多 DPI Setup.exe（C# WinForms + CLI）
profiles/         统一 LF 换行的 Profile v2 宿主定义与 index.json
third_party/      内嵌 MinHook + HDE 32/64（BSD-2-Clause；见 LOCAL_MODIFICATIONS.md）
build/            工具链探测、Profile 预检、核心总装与 5 项发布前审计门禁
tests/            ABI 布局、引导器冒烟、核心/UI/VHSV/UpdateChecker 与滤镜回归测试
VERSION           发布版本号唯一来源
build_all.py      单命令端到端编译、审计与打包入口
```

---

## 验证范围与已知限制

本仓库的质量声明严格区分 **常规自动化 CI / 离线套件**、**本机硬件 GPU 与专项压测** 以及 **真实宿主手工验收**，并对内存预算（含撤销与暂存缓冲）、端到端宿主读取次数及画面输出采用统一口径：

| 验证层级 | 入口命令与报告 | 覆盖范围与明确参数 |
| --- | --- | --- |
| **1. 常规自动化离线 / CI 套件** | `python -O build_all.py --skip-gpu-tests`（`out/build_all_report.json`、`out/zero_upstream_audit_report.json`、`out/installer-work/tests.log`） | • **Profiles（`build/check_profiles.py`）**：跨 `autocrlf=true/false` 与 `git archive` 校验规范 LF 换行与 SHA-256。<br>• **引导器（`loader/build_loader.py`）**：活体冒烟 + `13/13` 握手/路径校验/5 标志位/矛盾状态/临时文件清理测试。<br>• **核心、界面、OKLab 与模块套件（`/UNDEBUG`）**：清单锁定的 `22` 项核心/UI/VHSV/CrashGuard/Profile/UpdateChecker 测试（含中英双语界面与 `96–240 DPI` 零裁切校验）、ABI 布局校验、OKLab `96–240 DPI`（含 `300/320px` 极窄窗口）布局校验、3 套 JSON 解析器严格小数/区域设置/非法代理项测试，以及 BrushLab CPU 测试套件。<br>• **安装器套件（`28/28`）**：原子升级与退役滤镜回滚、提交后错误区分、轮询间隙早退与 `1/6/9.9/10/12s` 边界、超时/失联监视器恢复（`--resume-monitor` / `--confirm-keep` / `--restore-trial`）、同目录多 EXE 隔离与 UTF-8 `--check --json`（`hostSha256`）、共享锁瞬态重试、多 PID 乱序独立性、`latest.json` O(1) 探测（`500` 噪声文件）与按 PID 精确探测（`200` 噪声文件）、`32 MiB` 端到端哈希（`Inspect` + `InstallFiles` + `Apply` 合计 `<= 2` 次读取；备份校验单独计量）、`125` 字符路径预算、结构化隐私脱敏、法律文本规范摘要校验、矢量绘制应用图标（0 外部 `.ico`）、S08 令牌完整性与跨账号目录防护、更新源白名单 + 本地回环 SHA-256 下载/篡改拦截，以及 WinForms `100%–250%` 多 DPI 布局测试。 |
| **2. 本机硬件 GPU 与独立压测** | `python -O build_all.py`（需本机 D3D11 GPU）+ 独立压测脚本 | • **滤镜与 BrushLab D3D11 GPU 套件**：HLSL 计算着色器、CPU+撤销统一内存预算限制、代次保护异步取消、VRAM 脏瓦片驱逐与设备故障恢复。<br>• **独立大规模探针（非快速 CI 项目）**：`128–256 MiB` 宿主哈希读取与 `10,000` 文件运行目录扫描。<br>• 实际帧率高度取决于显卡型号、画布分辨率、笔刷尺寸与驱动版本——**本项目不做统一的帧率保证**。 |
| **3. 真实宿主手工验收** | 在副本作品上按目标宿主实测 | • 自动化测试绝不拉起任何专有宿主程序。真实宿主的保存/关闭/重开往返、Wintab/TabletPC 压感手感、多屏 `WM_DPICHANGED` 与实机笔刷 P95/P99 延迟仍需在目标宿主上手动验证。<br>• 工程与笔刷文件不污染性（`ColorMix` 不写入 `.sut`/`.clip` 扩展字段）已通过模块单测与定向验证，但升级后仍建议先在副本工程上试画确认。 |

- **资产来源与发布就绪度**：非开源库资产的权属记录详见 [`PROVENANCE.md`](PROVENANCE.md)。

---

## 从源码构建（Windows x64）

### 单命令全量编译、审计与安装包打包

版本号自动读取仓库根目录的 [`VERSION`](VERSION) 文件：

```powershell
python -O build_all.py
```

在无 Direct3D 11 硬件显卡的 CI 环境下运行：

```powershell
python -O build_all.py --skip-gpu-tests
```

所有构建产物均输出到 `out/`（已加入 `.gitignore`），并在 `out/build_all_report.json` 中逐阶段明确记录 `PASS`、`FAIL`、`SKIPPED` 或 `NOT_RUN`：

- `out/loader/AA_CSPPlusLoader.dll`
- `out/core/CSPPlusCore.dll`
- `out/brushlab/CSP_BrushLab.dll`
- `out/filters/dlls/SmoothFilter_*.dll`（31 个滤镜插件 + `SmoothFilter_NativePasses.dll`）
- `out/zero_upstream_audit_report.json`（5 项发布前审计门禁报告）
- `out/release/CSP Tool PLUS-<version>-Setup.exe`、`latest.json`、`SHA256SUMS.txt`、脱敏 `manifest.json`、`LICENSE`、`NOTICE`、`THIRD_PARTY_NOTICES.md`

### 发布托管与自动打 Tag 发版

推送与 [`VERSION`](VERSION) 一致的语义化 `v<version>` 标签（`MAJOR.MINOR.PATCH` 格式，例如 `v1.0.0` 或 `v1.1.0`）将自动触发 `.github/workflows/build.yml`，执行干净全量构建与全部发布门禁、校验 `SHA256SUMS.txt` 与 `latest.json`、发布 GitHub Release（附带 `Setup.exe`、`latest.json`、`SHA256SUMS.txt`、`manifest.json` 及法律文本），并可选同步静态 `latest.json` 到 GitHub Pages。安装器与宿主内 `清漆层 → 检查更新` 均优先访问 `releases/latest/download/latest.json`，失败时自动回退 GitHub Pages，不受 GitHub API 频率限制。

### 可选环境变量

| 变量名 | 用途 |
| --- | --- |
| `VCVARS64_BAT` | 手动指定 Visual Studio `vcvars64.bat` 路径 |
| `FXC_EXE` | 手动指定 Windows SDK `fxc.exe` 路径 |
| `CSC_EXE` | 手动指定 `.NET Framework` `csc.exe` 路径 |
| `CSPPLUS_UDM_MSVCP140` | 可选：指定旧版 `msvcp140.dll` 路径用于符号级 CRT 交叉校验 |
| `CSPPLUS_TEST_REAL_HOSTS` | 可选：分号分隔的真实宿主 EXE 路径，用于安装器只读 `--check` 测试 |
| `CSPPLUS_MIRROR_BASE_URL` | 可选：生成 `latest.json` 时前置写入 `asset.urls` 的 HTTPS 镜像前缀 |

### 发布前自动化 5 项硬门禁（`build/audit_zero_upstream.py`）

1. **源码隔离门禁**：扫描源码、头文件、汇编/包含文件、脚本、清单与配置文件，精确定位违规行并记录白名单理由。
2. **PE 导出/导入与二进制字符串审计**：校验 `CSPPlusCore.dll` 严格保留 22 个冻结导出、`AA_CSPPlusLoader.dll` 仅 1 个导出、0 导出转发器、0 历史旧 DLL 导入，以及全部 35 个 DLL 中 0 禁用残留字符串。
3. **二进制体积预算**：`CSPPlusCore.dll < 4 MB`，`AA_CSPPlusLoader.dll < 64 KB`。
4. **运行态兼容门禁**：强制校验 `/D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR=1`（`_Mtx_init_in_situ`）、面向加壳宿主的 `VirtualProtectEx` + `OpenProcess`，以及 `CSP_BrushLab.dll`、`AA_CSPPlusLoader.dll` 与全部 32 个滤镜对核心 DLL 零静态导入。
5. **回归测试套件**：依次运行活体 `LoadLibraryExW` ABI 冒烟、Triglav ABI 布局断言、引导器握手/路径安全测试、清单锁定的核心/UI/VHSV/UpdateChecker 套件（拒收杂散测试程序）、子模块套件（OKLab、CustomAdj JSON、TonalHooks）、GPU 滤镜与笔刷测试（若已安装 Windows Graphics Tools 将自动附带 D3D11 Debug Layer `debugLayer=1` 校验；传入 `--skip-gpu-tests` 时明确记为 `SKIPPED`），最后打包安装器并运行 28 项安装器测试。

---

## 问题反馈与安全

- **提交缺陷报告**：请使用 [`.github/ISSUE_TEMPLATE/bug_report.md`](.github/ISSUE_TEMPLATE/bug_report.md)，附带 CSP Tool PLUS `packageVersion`、宿主检查结果（执行 `Setup.exe --check --json "<宿主主程序路径>"` 并复制 `hostSha256`）、显卡与驱动版本、复现步骤，以及 **经人工复核的最小脱敏日志**。
- **默认隐私脱敏**：`Setup.exe --report` 默认在 `report.json`、`events.jsonl`、摘要及日志尾部掩码 Windows 用户目录名（兼容 `\` 与 `/`）、UNC 共享主机/共享名（`\\<UNC_HOST>\<UNC_SHARE>`）以及常见作品文件名（`<PROJECT>.clip`、`.psd` 等），仅使用不可逆 `targetId` 进行本地关联。由于自定义文件夹名或第三方日志行仍可能含个人名称，**公开发布前请务必自行检查内容**，切勿对公开议题使用 `--full-unredacted`，也切勿上传原始工程或宿主程序。
- **安全漏洞上报**：请遵循 [`SECURITY.md`](SECURITY.md) 通过私密渠道提交，勿直接创建公开 Issue。
- **参与贡献**：提交改动前请运行 `python -O build_all.py`（无硬件 GPU 时加 `--skip-gpu-tests`），保持所有测试在 `/UNDEBUG` 下开启断言，且不要提交 `out/` 下的生成产物。

---

## 许可证与第三方声明

不同类别的内容分别适用各自许可条款：

1. **CSP Tool PLUS 项目源码与二进制产物** — 采用 [**PolyForm Noncommercial License 1.0.0**](LICENSE)（`SPDX: PolyForm-Noncommercial-1.0.0`，完整条款亦可在安装器「关于」离线查看并随发行包附带）。允许非商业使用与非商业衍生作品；**未经权利人另行书面授权，禁止商业使用及衍生作品的商业分发。**
   ```text
   Required Notice: Copyright 2026 xxluer (https://github.com/FinderBGG/csp-tool-plus)
   ```
2. **内嵌第三方开源组件** — 仍适用各自原有的宽松开源协议（详见 [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) 与 [`third_party/minhook/LOCAL_MODIFICATIONS.md`](third_party/minhook/LOCAL_MODIFICATIONS.md)）：
   - **MinHook v1.3.4**（`c3fcafdc...`，含已记录的 `src/hook.c` `VirtualProtectCompat` 本地适配）+ **HDE 32/64** — BSD-2-Clause。
   - **`ok_color.h`**（Björn Ottosson）— MIT License。
3. **用户作品与宿主软件** — 本项目许可证仅约束 CSP Tool PLUS 自身代码与资源，不主张对您创作的作品拥有任何权利，也不改变任何宿主绘图软件的原有许可条款。如涉及商业作品制作流程或宿主软件授权条款疑问，请自行审阅相关协议并咨询专业法律顾问。
4. **资产来源记录**：图标、ABI 头文件与配置档案的来源说明详见 [`PROVENANCE.md`](PROVENANCE.md)。
