# CSP Tool PLUS 1.0.0 — 初始正式发布 / Initial Release

**[下载 / Download · Windows x64](https://github.com/FinderBGG/csp-tool-plus/releases/download/v1.0.0/CSP.Tool.PLUS-1.0.0-Setup.exe)**<!-- ci:size-mib:start --><!-- ci:size-mib:end -->

[中文指南](https://github.com/FinderBGG/csp-tool-plus/blob/v1.0.0/README.zh-CN.md) · [English guide](https://github.com/FinderBGG/csp-tool-plus/blob/v1.0.0/README.md) · [SHA-256](https://github.com/FinderBGG/csp-tool-plus/releases/download/v1.0.0/SHA256SUMS.txt)

## 简体中文

CSP Tool PLUS（清漆层）1.0.0 初始正式发布，提供 GPU 滤镜、流畅变形、调色预览、笔刷优化、安全恢复与手动检查更新，收录 5 个标准未加壳绘图软件兼容配置（含 CLIP STUDIO PAINT 5.0.4）。

**已安装较早的 1.0.0 测试包？** 请从上方重新下载覆盖安装。相同版本号下检查更新会提示“已是最新版”。

- **核心功能**　31 项 GPU 加速流畅滤镜、缩放/旋转与自由变换实时预览、调色实时预览、智能翻转、V-HSV 与混色增强、悬停混合模式预览、应用后期组、画笔浮窗、导航器与面板增强、缩时摄影导出、笔刷优化。
- **适用版本**　Windows 10 / 11 x64。标准未加壳版 CSP 5.2.1、5.2.0、5.1.5、5.0.4 和优动漫 PAINT PRO 4.0.5。请以安装器的 **检查兼容性** 结果为准。
- **安装或升级**　保存作品并退出绘图软件。运行安装器，选中主程序，先点 **检查兼容性**，确认支持后再点 **安装插件**。
- **首次启动**　装好后请在 15 分钟内打开绘图软件，就绪后保持运行至少 10 秒。先在作品副本上试画、撤销、保存和重开。

## English

Initial 1.0.0 release of CSP Tool PLUS with GPU smooth filters, Smooth Transform, live tonal previews, brush optimization, transactional recovery, and manual update checks for 5 standard unpacked builds (including CLIP STUDIO PAINT 5.0.4).

**Installed an earlier 1.0.0 build?** Download the installer above to update in place. Both builds share version 1.0.0, so update checks may report that it is up to date.

- **Key features**　31 GPU-accelerated smooth filters, live Scale/Rotate and Free Transform previews, smooth tonal previews, Smart Flip, V-HSV and Enhanced Blending, blend-mode hover preview, Apply Effects Group, Brush Quick HUD, Navigator and palette tools, timelapse export, and brush optimization.
- **Compatible builds**　Windows 10 or 11 x64, standard unpacked builds of CSP 5.2.1, 5.2.0, 5.1.5, 5.0.4 and UDM PAINT PRO 4.0.5. Confirm your copy with **Check Compatibility**.
- **Install or upgrade**　Save your work and close the app. Run Setup, select the app executable, and click **Check Compatibility**. If supported, click **Install**.
- **First launch**　Start the app within 15 minutes and leave it open for at least 10 seconds after it finishes loading. Try drawing, undoing, saving and reopening a copy of a project.

<details>
<summary>校验安装包 · Verify the installer</summary>

在下载目录打开 PowerShell。若浏览器更改了文件名，请替换路径。

Open PowerShell in the download folder. Adjust the path if your browser renamed the file.

```powershell
(Get-FileHash -LiteralPath '.\CSP.Tool.PLUS-1.0.0-Setup.exe' -Algorithm SHA256).Hash
```

<!-- ci:checksum-block:start -->
完整字节数与 SHA-256 请对照本版 [SHA256SUMS.txt](https://github.com/FinderBGG/csp-tool-plus/releases/download/v1.0.0/SHA256SUMS.txt)（对应空格版条目 `CSP Tool PLUS-1.0.0-Setup.exe`）。

Compare the size and SHA-256 against [SHA256SUMS.txt](https://github.com/FinderBGG/csp-tool-plus/releases/download/v1.0.0/SHA256SUMS.txt) (space-separated entry `CSP Tool PLUS-1.0.0-Setup.exe`).
<!-- ci:checksum-block:end -->

</details>

[反馈问题 · Report an issue](https://github.com/FinderBGG/csp-tool-plus/issues/new?template=bug_report.md) · [非商业许可 · PolyForm Noncommercial 1.0.0](https://github.com/FinderBGG/csp-tool-plus/blob/v1.0.0/LICENSE) · [NOTICE](https://github.com/FinderBGG/csp-tool-plus/blob/v1.0.0/NOTICE) · [第三方声明 · Third-party notices](https://github.com/FinderBGG/csp-tool-plus/blob/v1.0.0/THIRD_PARTY_NOTICES.md)
