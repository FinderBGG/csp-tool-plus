#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdint.h>
#include <string>
#include <vector>
namespace LayerLabel { struct Style; enum class Field : uint8_t; }
namespace CanvasFlipModule { enum class PivotMode : int; }
namespace CspProfileV2 {
enum class ModuleStatus : uint8_t;
struct IdleGateBinding;
struct WorkTimeDisplayBinding;
struct MenuBinding;
struct FilterPluginMenuBinding;
struct NativeSkinBinding;
struct LayerLabelBinding;
struct NativePrefBinding;
struct NativeAboutBinding;
}
struct WorkTimeStyle {bool enabled;std::wstring pattern;unsigned generation;};

enum class SettingsPage : int {
    Tools = 0,
    LayerLabel = 1,
    WorkTime = 2,
    History = 3,
    BrushOptimize = 4,
    BrushSizeHud = 5
};

// Theme & callback bridge for embedding the LayerLabel 3-row slot editor & preview
// inside the unified CSP-native left-sidebar settings dialog.
struct LayerLabelUiBridge {
    LayerLabel::Style* draft = nullptr;
    LayerLabel::Field* selectedField = nullptr;
    std::wstring* statusText = nullptr;
    HWND hostDialog = nullptr;
    void(*onChanged)(HWND hostDialog, void* userData) = nullptr;
    void* userData = nullptr;
    HFONT font = nullptr;
    HFONT smallFont = nullptr;
    HFONT tinyFont = nullptr;
    HBRUSH bodyBrush = nullptr;
    COLORREF panel = RGB(78, 78, 78);
    COLORREF content = RGB(61, 61, 61);
    COLORREF control = RGB(103, 103, 103);
    COLORREF text = RGB(218, 218, 218);
    COLORREF border = RGB(114, 114, 114);
    COLORREF muted = RGB(161, 161, 161);
    COLORREF accent = RGB(103, 121, 158);
    int dpi = 96;
};

bool InitializeCspPlus(HMODULE self,void* base,const wchar_t* ini);
void InitializeCspPlusSettings(HMODULE self,void* base,const wchar_t* ini,bool prepareT2Defaults=true);
void SetNativeSkinBinding(const CspProfileV2::NativeSkinBinding* binding, uint32_t nativeWindowHandleRva = 0);
void SetNativePrefBinding(const CspProfileV2::NativePrefBinding* binding) noexcept;
void SetNativeAboutBinding(const CspProfileV2::NativeAboutBinding* binding) noexcept;
void SetBrushOptimizeSupported(const wchar_t* ini, bool supported) noexcept;
void ScheduleBrushOptimizeStartupSync();
void SetModuleStatusQueryCallback(CspProfileV2::ModuleStatus(*cb)(const char* moduleName)) noexcept;
bool InitializeCspPlusMenu(void* base);
bool InitializeCspPlusMenu(void* base, const CspProfileV2::MenuBinding* binding);
bool InitializeCspPlusFilterMenu(void* base, const CspProfileV2::FilterPluginMenuBinding* binding);
void ConfigureFilterMenuMode(const wchar_t* iniPath) noexcept;
bool IsDualFilterMenuEnabled() noexcept;
bool InitializeUdmSmoothFilterZhRedirect(void* base) noexcept;
void ShutdownUdmSmoothFilterZhRedirect() noexcept;
void ShutdownCspPlusMenu() noexcept;
struct SmoothFilterCategoryStatus {
    std::wstring categoryName;
    std::vector<std::wstring> itemNames;
};
std::vector<SmoothFilterCategoryStatus> GetLoadedSmoothFilterCategories();
void SetCspPlusMenuReadyCallback(void(*cb)()) noexcept;
bool InitializeWorkTimeDisplay(void* base);
bool InitializeWorkTimeDisplay(void* base, const CspProfileV2::WorkTimeDisplayBinding* binding);
void ShutdownWorkTimeDisplay() noexcept;
WorkTimeStyle GetWorkTimeStyle();
void ShowSettingsPage(SettingsPage page);
void ShowWorkTimeStyle();
void ShowFunctionSettings();
bool ShowAboutDialog();
bool SaveCanvasFlipPivotMode(CanvasFlipModule::PivotMode mode);
bool SaveScrollbarHiddenPalettes(const std::wstring& serialized);
bool IsNativeSkinReady();
void InitializeLayerLabelSettings(HMODULE self,void* base,const wchar_t* ini);
LayerLabel::Style GetLayerLabelStyle();
bool SaveLayerLabelStyle(const LayerLabel::Style& style);
void ShowLayerLabelStyle();
const wchar_t* EnsureLayerLabelSlotEditorClass(HMODULE self);
void DrawLayerLabelPreview(const DRAWITEMSTRUCT* d, const LayerLabelUiBridge* ui);
bool InitializeLayerLabelDisplay(void* base);
bool InitializeLayerLabelDisplay(void* base, const CspProfileV2::LayerLabelBinding* binding);
void ShutdownLayerLabelDisplay() noexcept;
bool IsLayerLabelDisplayReady() noexcept;
void SetLayerLabelSupported(bool supported) noexcept;
void RequestLayerListRepaint();
void PublishWorkTime(int64_t milliseconds);
void RestoreGettingStarted();
extern void CspIdleLog(const char*);
extern bool CspVerboseDiagnostics();
