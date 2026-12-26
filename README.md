<div align="center">

<img src="assets/branding/csp-tool-plus-icon.png" alt="CSP Tool PLUS" width="144" height="144" />

# CSP Tool PLUS（清漆层）

**简体中文** · [English](README.en-US.md)

面向 **CLIP STUDIO PAINT** 与 **优动漫 PAINT PRO** 的非官方 Windows 性能与体验增强插件

[![release](https://img.shields.io/github/v/release/FinderBGG/csp-tool-plus?style=flat&label=release&color=2ea043)](https://github.com/FinderBGG/csp-tool-plus/releases/latest)
[![stars](https://img.shields.io/github/stars/FinderBGG/csp-tool-plus?style=social)](https://github.com/FinderBGG/csp-tool-plus/stargazers)
[![downloads](https://img.shields.io/github/downloads/FinderBGG/csp-tool-plus/total?style=flat&label=downloads&color=2ea043)](https://github.com/FinderBGG/csp-tool-plus/releases)
![platform](https://img.shields.io/badge/platform-Windows%2010%2F11%20x64-0e8a9c?style=flat)
[![license](https://img.shields.io/badge/license-PolyForm--Noncommercial--1.0.0-4c566a?style=flat)](LICENSE)

拖动滑块实时预览 GPU 滤镜，围绕笔尖翻转画布，加速调色变形与笔刷响应，或给多个图层批量应用后期效果。

[下载最新版](https://github.com/FinderBGG/csp-tool-plus/releases/latest) · [功能概览](#当前发布主要功能) · [兼容与安装](#兼容与安装) · [更新与卸载](#更新与卸载) · [常见问题](#常见问题) · [开发指南](docs/DEVELOPMENT.zh-CN.md)

</div>

## 当前发布主要功能

| 功能 | 能做什么 |
| --- | --- |
| 流畅调色 | 实时预览曲线、色阶、色彩平衡、色相和饱和度等调色变化。 |
| 流畅滤镜 | 31 项滤镜支持 GPU 预览，包括镜头模糊、径向模糊和旋转模糊。确认时按完整画质渲染。部分内置滤镜也支持 GPU 加速。 |
| 流畅变形 | 缩放、旋转或自由变换时可实时预览。确认或取消后恢复原生渲染。GPU 透视预览仅适用于 CSP。 |
| 智能翻转 | 围绕笔尖、画布中心或窗口中心翻转视图或画布。可调整长按翻转快捷键的重复间隔。 |
| 选色与混色 | 方形色环可切换 HSV 和 V-HSV。指针悬停在混色面板时可用撤销、重做、清除、填充和缩放快捷键。混合模式增强提供鲜艳、深沉、轮廓散焦和通常化透明像素选项，不改变文件格式。 |
| 混合模式预览 | 悬停对比图层混合模式，预览不增加撤销记录。插件为 CSP 5.0.4、5.1.5 和优动漫 PAINT PRO 4.0.5 提供此功能，CSP 5.2.0、5.2.1 使用原生预览。 |
| 应用后期组 | 将未锁定的非空 `EFFECTS` / `后期` 组应用到下方符合条件的图层，含同级文件夹中的图层。完成后隐藏并锁定原组，可一次撤销。 |
| 画笔浮窗 | 默认按住 `Ctrl + Alt` 在光标附近调整笔刷大小、不透明度和画笔浓度等参数。可修改浮窗位置和触发组合。 |
| 导航器与面板 | 在导航器查看实时、黑白或颜色配置预览。展开窄搜索框、按面板隐藏滚动条，或自定义图层标签和工作时间显示。 |
| 缩时摄影 | 自定义导出时长和分辨率，新增 16:10 画面比例预设，并实时显示输出尺寸。 |
| 笔刷优化 | 安装器新建配置时默认开启笔尖跟随和 CPU、GPU 加速，路径补画默认关闭。已有配置会保留。可在工具设置中分别调整或用总开关停用。 |

**从哪里打开？** 在 **清漆层 → 工具设置** 中启用或关闭功能。加速滤镜默认整合在原有的 **滤镜** 菜单中。灰色选项表示当前版本或环境不可用。

## 兼容与安装

清漆层适用于 **Windows 10 / 11（64 位）**。下表列出 1.0.0 的标准版兼容范围。不同版本可用的功能有所不同。

| 绘图软件 | 标准版兼容列表 |
| --- | --- |
| CLIP STUDIO PAINT | 5.2.1、5.2.0、5.1.5、5.0.4 |
| 优动漫 PAINT PRO | 4.0.5 |

即使版本号相同，不同地区或渠道的主程序也可能有差异。安装器会核对主程序的文件指纹（SHA-256），请以 **检查兼容性** 的结果为准。

1. **保存并备份作品**，完全退出绘图软件。
2. 打开[最新发布页](https://github.com/FinderBGG/csp-tool-plus/releases/latest)，在 **Assets** 中下载文件名以 `-Setup.exe` 结尾的安装器。
3. 运行安装器，选择绘图软件的主程序 `.exe`，点击 **检查兼容性**。如果显示“不支持”，安装器默认会阻止安装。
4. 确认支持后点击 **安装插件**。请在安装或升级后 **15 分钟内** 启动绘图软件，就绪后保持运行至少 **10 秒**。若一直未启动，安装器可能自动还原。
5. 在作品副本上试画并撤销，再保存、关闭并重新打开副本。确认画面正常后，再处理原稿。

## 更新与卸载

- **检查更新**　在 **清漆层 → 检查更新** 中查看结果，再点发布页按钮打开浏览器。安装器中的 **更新** 会手动检查版本。发现新版时，点 **下载并启动新版**，安装器会先校验 SHA-256。
- **升级**　退出绘图软件，用新版安装器选择同一主程序，检查兼容性后点击 **安装插件**。若较早的 1.0.0 提示已是最新版，但你需要新增的 CSP 5.0.4 支持，请从 [1.0.0 发布页](https://github.com/FinderBGG/csp-tool-plus/releases/tag/v1.0.0) 重新下载安装器。
- **卸载**　退出绘图软件，在安装器中选择原来的主程序并点击 **卸载**。安装器会移除插件并还原安装前的文件，保留个人设置（`CSPMOD-Idle.ini`）、备份和诊断日志。

## 常见问题

<details>
<summary>缺少运行库怎么办？需要独立显卡吗？</summary>

安装器需要 .NET Framework 4.x。如果提示缺少 Visual C++ 运行库，请安装 [Microsoft Visual C++ x64 运行库](https://learn.microsoft.com/zh-cn/cpp/windows/latest-supported-vc-redist?view=msvc-170)，再检查兼容性。

建议使用支持 Direct3D 11 的硬件显卡。缺少硬件加速时，大多数流畅滤镜会回退到 Direct3D 11 软件渲染（WARP）或软件原生路径，大画布和大半径模糊的预览可能会变慢。镜头模糊以及透视变形、笔刷的 GPU 加速需要支持 Direct3D 11 的硬件显卡。

</details>

<details>
<summary>启动验证没有完成，或安装时断电了，怎么处理？</summary>

- **启动后很快就关了**　如果安装器提示已就绪但在 10 秒内提前退出，请重新启动绘图软件，就绪后保持运行至少 10 秒。
- **启动验证失败**　如果插件初始化失败或在就绪前退出，安装器会在绘图软件退出后尝试回滚（升级时退回上一版，首次安装时移除插件）。请查看安装器结果，保留备份和诊断日志。
- **监测中断或超过 2 小时**　重新选择主程序，点击 **检查兼容性**。选择 **恢复监测** 可重新验证。要保留当前安装，请选 **保留 / 还原… → 确认保留**。要移除插件，请取消弹窗，回到主界面点击 **卸载**。
- **安装或卸载中途断电**　关闭绘图软件，重新执行上次的安装或卸载操作。请保留 `CSPPlus-pending.json`、`CSPPlus-install.json` 和 `CSPPlus-backups` 文件夹，供安装器恢复。
- **升级后想退回上一版**　先检查兼容性。仅在本次升级仍处于待验证状态、无未完成安装事务且绘图软件已退出时，才可使用[试装回滚命令](docs/DEVELOPMENT.zh-CN.md#安装器命令行)（已完成验证或确认保留的安装会被拒绝执行）。首次安装待验证时执行该命令会移除插件；常规卸载会还原到首次安装前的状态。

</details>

<details>
<summary>怎样切换语言或调出画笔浮窗？</summary>

在 **清漆层 → 工具设置 → 全局开关 → 界面语言** 中选择跟随系统、简体中文或 English，点击 **确定** 保存。顶层菜单名称会在下次启动时更新。安装器界面也可在 **关于** 窗口左下角切换语言。

默认按住 `Ctrl + Alt` 或点 **清漆层 → 画笔浮窗** 打开。在工具设置的 **画笔浮窗** 页，可更改或关闭修饰键触发，另可调整九宫格参照位置与偏移。

</details>

## 反馈与许可

- [反馈问题](https://github.com/FinderBGG/csp-tool-plus/issues/new?template=bug_report.md)时，请附插件版本、兼容性结果、显卡信息和复现步骤。分享前检查日志中的姓名、路径和作品名。请勿上传作品、绘图软件主程序或未脱敏日志。
- 安全问题请按[安全策略](SECURITY.md)私下报告。开发者可查阅[构建与测试指南](docs/DEVELOPMENT.zh-CN.md)及[版本记录](https://github.com/FinderBGG/csp-tool-plus/releases)。

本项目独立开发，未获绘图软件厂商背书或赞助。插件会在绘图软件运行时改变部分功能的行为，仓库不包含绘图软件本体。

插件源码和二进制文件采用 [PolyForm Noncommercial 1.0.0 非商业许可](LICENSE)。本项目不主张对你的作品拥有任何权利。另见[版权声明](NOTICE)、[第三方许可](THIRD_PARTY_NOTICES.md)与[资源来源](PROVENANCE.md)。

```text
Required Notice: Copyright 2026 xxluer (https://github.com/FinderBGG/csp-tool-plus)
```
