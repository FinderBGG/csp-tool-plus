#pragma once
/*
 * ToolPlusAboutContent.h — Clean-room About dialog content for 清漆层 / CSP Tool PLUS
 *
 * Original authorship for the zero-upstream CSPPlusCore.dll clean-room build.
 * Supports dynamic Simplified Chinese / English selection via CspPlus::UiLanguage.
 */

#include "CspPlusVersion.h"
#include "UiLanguage.h"

namespace ToolPlusAboutContent {

inline constexpr wchar_t NameZh[] = L"清漆层 / CSP Tool PLUS";
inline constexpr wchar_t NameEn[] = L"CSP Tool PLUS";

inline constexpr wchar_t TitleZh[] = L"关于清漆层";
inline constexpr wchar_t TitleEn[] = L"About CSP Tool PLUS";

inline constexpr wchar_t Version[] = L"Version " CSPPLUS_PRODUCT_VERSION_W L" (Clean Core)";

inline constexpr wchar_t CreditZh[] = L"清漆层（CSP Tool PLUS）— 独立洁净核心架构";
inline constexpr wchar_t CreditEn[] = L"CSP Tool PLUS — Independent Clean-Room Core";

inline constexpr wchar_t ProjectUrl[] = CSPPLUS_PROJECT_URL_W;

inline constexpr wchar_t VersionNotesLabelZh[] = L"版本说明：";
inline constexpr wchar_t VersionNotesLabelEn[] = L"Version Notes:";

inline constexpr wchar_t TextZh[] =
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

inline constexpr wchar_t TextEn[] =
    L"Disclaimer\r\n"
    L"CSP Tool PLUS is a free performance and workflow enhancement plugin for CLIP STUDIO PAINT and UDM PAINT.\r\n"
    L"It integrates directly with the host application; on unverified host builds, individual modules may degrade safely or carry stability risks.\r\n"
    L"This software is provided as-is without warranty. Please verify stability and back up your work before production use.\r\n"
    L"You assume all responsibility for outcomes arising from using this plugin.\r\n"
    L"\r\nKey Features\r\n"
    L"1. Smooth Tonal Adjust & OKLab Layers: Responsive previews for Hue/Saturation/Luminosity, Color Balance, and Tone Curve, plus custom OKLab Curve and OKLab HSL adjustment layers.\r\n"
    L"2. Smooth Filters++ (31 GPU-accelerated filters + native Filter Gallery / Color Filter acceleration): Interactive GPU drag previews with frame-budget adaptive sampling and full-quality commit on release.\r\n"
    L"3. Smooth Transform: Real-time D3D11 GPU drag preview and visual smoothing during transforms, restoring native rendering on commit or cancel.\r\n"
    L"4. Apply Effects Group: Applies post-processing effects to eligible layers beneath an effects folder in the same parent group as a single undo step.\r\n"
    L"5. Smart Flip & View Cache: Flips the view or canvas in place around the brush tip, canvas center, or window center, with configurable long-press intervals.\r\n"
    L"6. V-HSV Color Space: Perceptually uniform V-HSV color picking in the native square color wheel and HSV sliders, with an inline H/V toggle.\r\n"
    L"7. UI & Workflow Enhancements: Custom layer label rows, work-time formatting with PC idle gating, hideable palette scrollbars, unified color-mixing palette, live Navigator preview, Brush Quick HUD, and custom timelapse export.\r\n"
    L"8. Brush Optimization (Beta): Path catch-up, brush tip cursor follow, independent CPU parallel & GPU VRAM pipelines, region tail batching, and enhanced color blending options (experimental features default to off).\r\n"
    L"\r\nModule availability depends on the current host environment and Profile v2 verification.\r\n";

// Legacy constant aliases preserved for existing callers / tests.
inline constexpr wchar_t Name[] = L"清漆层 / CSP Tool PLUS";
inline constexpr wchar_t Title[] = L"关于清漆层";
inline constexpr wchar_t Credit[] = L"清漆层（CSP Tool PLUS）— 独立洁净核心架构";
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

inline const wchar_t* LocalizedName() noexcept { return CspPlus::UiLanguage::Pick(NameZh, NameEn); }
inline const wchar_t* LocalizedTitle() noexcept { return CspPlus::UiLanguage::Pick(TitleZh, TitleEn); }
inline const wchar_t* LocalizedCredit() noexcept { return CspPlus::UiLanguage::Pick(CreditZh, CreditEn); }
inline const wchar_t* LocalizedVersionNotesLabel() noexcept { return CspPlus::UiLanguage::Pick(VersionNotesLabelZh, VersionNotesLabelEn); }
inline const wchar_t* LocalizedText() noexcept { return CspPlus::UiLanguage::Pick(TextZh, TextEn); }

} // namespace ToolPlusAboutContent
