#pragma once
/*
 * ToolPlusAboutContent.h — Clean-room About dialog content for 清漆层 / CSP Tool PLUS
 */

#include "CspPlusVersion.h"

namespace ToolPlusAboutContent {
inline constexpr wchar_t Name[] = L"清漆层 / CSP Tool PLUS";
inline constexpr wchar_t Title[] = L"关于清漆层";
inline constexpr wchar_t Version[] = L"Version " CSPPLUS_PRODUCT_VERSION_W L" (Clean Core)";
inline constexpr wchar_t Credit[] = L"清漆层（CSP Tool PLUS）— 独立洁净核心架构";
inline constexpr wchar_t ProjectUrl[] = CSPPLUS_PROJECT_URL_W;
inline constexpr wchar_t Text[] =
    L"免责声明\r\n"
    L"清漆层是面向 CLIP STUDIO PAINT 与优动漫 PAINT 的免费性能与体验增强插件。\r\n"
    L"清漆层会以插件方式接入宿主程序；在未验证的新宿主环境中使用时，部分模块可能自动降级或存在不稳定风险。\r\n"
    L"清漆层不提供任何担保。请在正式生产项目前自行验证相关功能的稳定性并妥善备份工程。\r\n"
    L"任何因使用清漆层导致的结果均由使用者自行承担。\r\n"
    L"\r\n功能介绍\r\n"
    L"1. 流畅调色与 OKLab 调整图层：优化色相/饱和度/明度、色彩平衡、色调曲线等预览响应，支持 OKLab 曲线与 OKLab HSL 调整图层。\r\n"
    L"2. 流畅滤镜++（31 项 GPU 加速滤镜 + 原生滤镜库/彩色滤镜加速）：支持 GPU 交互拖动预览（大半径或高分辨率交互预览时可按帧预算自适应采样，松手确认后按完整质量渲染；实际帧率与最终像素偏差取决于硬件、画布尺寸与参数，详见实测回归记录）。\r\n"
    L"3. 流畅变形：D3D11 GPU 实时拖动预览与视觉平滑（性能受画布尺寸与显卡条件影响），确认或取消后恢复原生渲染。\r\n"
    L"4. 应用后期组：将后期效果应用于同一父组内、后期组下方的可处理图层，合并为单条历史记录。\r\n"
    L"5. 智能翻转与视图缓存：翻转视图或整张画布时按笔尖/画布中心/窗口中心原位翻转，可调长按间隔。\r\n"
    L"6. V-HSV 色彩空间：在原生方形色环与 HSV 滑块上提供感官更均匀的 V-HSV 选色模式，支持 H/V 按钮随时切换。\r\n"
    L"7. 界面与效率增强：自定义图层描述、工作时间样式与电脑输入空闲门控、面板滚动条隐藏、混色面板优化、导航器实时预览、快速笔刷尺寸浮窗、缩时摄影自定义导出。\r\n"
    L"8. 笔刷优化（实验性）：路径补画、笔尖跟随、CPU 并行加速与 GPU 显存加速双独立开关、行尾批次与自然媒介选项（实验功能默认关闭，请在非生产工程中先行验证）。\r\n"
    L"\r\n各功能是否可用，以当前宿主环境与 Profile v2 校验结果为准。\r\n";
} // namespace ToolPlusAboutContent
