# 清漆层开发指南

[返回中文首页](../README.zh-CN.md) · [English](DEVELOPMENT.md) · [安装器命令行](#安装器命令行) · [测试与报告](#测试与报告) · [源码导览](#源码导览)

只想安装插件？请用[发布页](https://github.com/FinderBGG/csp-tool-plus/releases/latest)的安装器。以下构建步骤供开发和测试使用。

## 从源码构建

在 Windows x64 上准备以下工具，然后在仓库根目录打开 PowerShell。

- Visual Studio 2022 或 Build Tools，安装「使用 C++ 的桌面开发」工作负载。需要 `cl.exe`、`ml64.exe`、`link.exe` 和 `rc.exe`。
- Windows 10 或 11 SDK，包含编译着色器的 `fxc.exe`。
- .NET Framework 4.x 及其 `csc.exe` 编译器、Python 3.10 或更高版本。

```powershell
python -m pip install --require-hashes -r requirements-release.txt
python -O build_all.py
```

没有可用的 Direct3D 11 硬件时，将第二条命令换为 `python -O build_all.py --skip-gpu-tests`。硬件测试会标为 `SKIPPED`。发布构建使用[锁定依赖](../requirements-release.txt)，版本取自 [VERSION](../VERSION)。

## 测试与报告

[构建脚本](../build_all.py)按顺序检查兼容性配置，编译引导器、滤镜、笔刷和核心，运行核心与界面测试，再执行预打包检查、生成安装器并测试。先核对报告里的 `build_id`、源码摘要、版本和运行参数，避免读到旧结果。

| 要检查什么 | 在哪里看 |
| --- | --- |
| 本轮构建是否完成 | `out/build_all_report.json` 中的 `overall_passed`、各阶段状态与 GPU 测试状态 |
| 预打包检查 | `out/zero_upstream_audit_report.json`。五项检查覆盖源码、DLL 导入导出与残留字符串、文件大小、运行时兼容性和回归测试。 |
| 安装器与试装恢复 | `out/installer-work/tests.log`。关注升级、异常恢复、回执匹配、隐私和许可资源。 |
| 最终产物 | `out/release/` 下的安装器、`latest.json`、`manifest.json`、`SHA256SUMS.txt` 和许可文件 |

- **离线测试**覆盖配置摘要、启动状态、原生界面、JSON 解析、笔刷 CPU 路径和模拟安装。保留 `/UNDEBUG` 和故意失败的断言对照（`b03_negative_control_tests.cpp`）。只复核配置时可运行 `python -O build/check_profiles.py`。
- **硬件测试**使用不带跳过参数的完整构建。记录显卡、驱动、输入尺寸、预览耗时和最终像素误差。安装 Windows Graphics Tools 后需确认实际输出 `debugLayer=1`，再报告调试层结果。独立大文件与万份历史记录压测单独记录。
- **真实绘图软件验收**使用作品副本，验证压感、撤销、保存后重开、跨屏缩放和笔刷延迟。自动化用例无法覆盖这些实际操作。

## 安装器命令行

在 PowerShell 中粘贴安装器和绘图软件主程序的完整路径。以下示例只检查兼容性和安装状态。指定 `--output` 目录或出错时可能保存本地诊断记录。

```powershell
$setup = (Read-Host '安装器 .exe 路径').Trim('"')
$app = (Read-Host '绘图软件主程序 .exe 路径').Trim('"')
& $setup --check --json $app | Out-String
```

检查 `supportState`、`dependenciesOk`、`verification` 和 `pendingActionRequired`。退出码为 0 只代表检查执行成功（包括检测到不支持版本的情况）。反馈版本问题时可提供 `packageVersion` 和 `hostSha256`，先移除输出中的个人路径。

按需在同一会话中选择一条命令。**请勿依次执行整张表。** 恢复或卸载前，先退出绘图软件并确认 `$app` 是原目标。`pendingActionRequired` 也可能表示安装事务中断，须结合 `verification` 和 `trialNotice` 判断。发现 `CSPPlus-pending.json` 时先恢复原安装或卸载操作。

| 命令 | 用途 |
| --- | --- |
| `& $setup --check-update --json $app` | 手动检查版本。只有 `currentHostKnown` 为真时，`currentHostSupportedInLatest` 才能说明该主程序是否匹配。省略 `$app` 只查版本。 |
| `& $setup --report $app` | 导出诊断包。分享前仍需手动检查路径和作品名，不要公开 `--full-unredacted` 输出。 |
| `& $setup --resume-monitor $app` | 重新启动 2 小时的验证监测。 |
| `& $setup --confirm-keep $app` | 保留当前安装并结束待验证提示。这个操作不能替代实际试画。 |
| `& $setup --restore-trial $app` | 回滚待验证的升级；首次安装待验证时移除插件。若存在未完成事务（`CSPPlus-pending.json`）或安装已验证/确认保留，将拒绝执行（此时请改用常规卸载）。 |
| `& $setup --uninstall $app` | 常规卸载，恢复首次安装前的文件。 |

安装器按主程序 SHA-256 选择配置。未匹配时默认拒绝安装。`--allow-unsupported-trial` 仅用于明确选择未支持版本试装，不能赋予版本兼容性。受保护目录可能触发 Windows 权限提示。如安装器无法以普通用户身份启动绘图软件，请手动打开。

安装或卸载中断时，保留 `CSPPlus-pending.json`、`CSPPlus-install.json` 和 `CSPPlus-backups`，关闭绘图软件后重新执行原操作。若提示备份损坏，请保留现场和日志。安装器仅在缺少 `CSPMOD-Idle.ini` 时写入初始设置。新配置默认开启笔刷优化、笔尖跟随和 CPU 加速，未指定的 GPU 开关继承 CPU 设置，路径补画默认关闭。没有 INI 时，代码默认关闭这些选项。

## 源码导览

| 入口 | 职责 |
| --- | --- |
| [loader](../loader/) · [include](../include/) | 引导器核对核心路径与接口，初始化、提交或中止，并记录启动结果。共享接口见 `CspPlusExports.h`。 |
| [core](../core/) · [profiles](../profiles/) | 核验兼容性配置和运行时条件。检查失败时，相关功能可能停用或降级。 |
| [ui](../ui/) · [modules](../modules/) | 菜单、工具设置、语言、调色、变形、图层、混合模式增强与导出功能。流畅滤镜默认替换原生 `滤镜` 菜单对应项（运行时设置 `CSPPLUS_DUAL_FILTER_MENU=1` 可并排显示 `滤镜++` 供开发对照）。 |
| [filters](../filters/) · [brushlab](../brushlab/) | 31 项流畅滤镜、原生滤镜加速与独立笔刷引擎。多数流畅滤镜与原生加速可回退至 WARP 或 CPU/原生路径；镜头模糊及笔刷、透视变形的 GPU 管线需要硬件 Direct3D 11。 |
| [installer](../installer/) | 双语安装器、命令行、备份与恢复、启动验证、更新及诊断。 |
| [build](../build/) · [tests](../tests/) | 工具链探测、[预打包检查](../build/audit_zero_upstream.py)与回归用例。另见[笔刷测试清单](../brushlab/test_inventory.json)。 |

## 构建选项与发布

| 可选环境变量 | 用途 |
| --- | --- |
| `VCVARS64_BAT`、`FXC_EXE`、`CSC_EXE` | 指定对应工具的路径。 |
| `CSPPLUS_UDM_MSVCP140` | 指向旧版 `msvcp140.dll`，额外核对运行库符号。 |
| `CSPPLUS_TEST_REAL_HOSTS` | 用分号分隔绘图软件主程序路径，供安装器测试执行兼容性检查。 |
| `CSPPLUS_MIRROR_BASE_URL` | 在 `latest.json` 中添加候选 HTTPS 下载地址。安装器仅尝试符合 `IsAllowedAssetUrl` 规则的地址，普通第三方域名会跳过。 |
| `CSPPLUS_DUAL_FILTER_MENU` | 运行时设为 `1` 可并排显示 `滤镜++` 菜单供开发对照。 |

[Windows 工作流](../.github/workflows/build.yml)在 CI 中跳过 GPU 硬件测试。与 `VERSION` 匹配的 `v<主版本>.<次版本>.<修订号>` 标签推送会触发发布。根目录 [RELEASE_NOTES.md](../RELEASE_NOTES.md) 的首行 `# 标题` 会作为发布标题，其余内容作为正文，并在发布时自动注入当次构建的安装包字节数与 SHA-256，同时提取中英摘要写入 `latest.json`。工作流先核验摘要及更新清单，再上传并检查安装包地址。GitHub Pages 单独部署，需独立检查结果。

**版本和下载名**　两端更新器按版本号判断更新。更换已发布的安装包时请递增版本并使用新标签。GitHub 下载文件名用点号替换空格，`SHA256SUMS.txt` 中仍是构建时的空格版。校验时对实际下载文件计算摘要，匹配对应条目的值。

提交前请检查本次测试结果，不要提交 `out/` 下的生成文件。发布材料需保留 [LICENSE](../LICENSE)、[NOTICE](../NOTICE) 和[第三方声明](../THIRD_PARTY_NOTICES.md)。另见 [MinHook 本地修改](../third_party/minhook/LOCAL_MODIFICATIONS.md)及[资产来源记录](../PROVENANCE.md)。
