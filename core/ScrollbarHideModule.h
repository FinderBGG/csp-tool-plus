#pragma once
#include <cstddef>
#include <cstdint>

// Companion-owned feature (CSP 5.1.5 per-palette scrollbar hiding):
// Adds a checkable "隐藏滚动条" item to every palette's top-left options menu
// (≡), hiding the scrollbar and reclaiming its right-hand column (and bottom
// row if horizontal) while keeping mouse-wheel scrolling fully functional.
// Master switch lives in 全局开关 -> 视觉优化. Never pass this bit into the
// Companion feature bit kept outside FeatureBits::AllCore.
namespace CspProfileV2 { struct ScrollbarHideBinding; }

namespace ScrollbarHideModule {
inline constexpr std::uint32_t Feature = 1024;

// Native palette options-menu (≡) extension API hosted by PWBooth::OnMenuButtonEvent.
// Supports both top-level items and native nested submenus (二级菜单) independently of
// whether scrollbar hiding itself is toggled ON or OFF.
struct PaletteMenuSubItemSpec {
    const wchar_t* label = nullptr;
    std::uint32_t  cmdId = 0;
};

struct PaletteMenuBuilderApi {
    std::uint32_t (*registerCommand)(const char* guid, const char* name) = nullptr;
    bool (*containsViewInSubtree)(void* rootView, void* targetView) = nullptr;
    bool (*menuHasItemId)(void* menu, std::uint32_t itemId) = nullptr;
    bool (*menuHasCommand)(void* menu, std::uint32_t cmdId) = nullptr;
    bool (*addSeparator)(void* menu) = nullptr;
    bool (*addSubmenu)(void* menu,
                       const wchar_t* title,
                       std::uint32_t parentItemId,
                       const PaletteMenuSubItemSpec* items,
                       size_t itemCount,
                       bool prependSeparator) = nullptr;
};

struct PaletteMenuExtension {
    const char* name = nullptr;
    void (*onQueryMenu)(void* booth, void* activeView, void* menu, const PaletteMenuBuilderApi* api) = nullptr;
    bool (*onCommandQuery)(void* booth, void* activeView, std::uint32_t cmdId, bool* outEnabled, bool* outChecked) = nullptr;
    bool (*onCommandExecute)(void* booth, void* activeView, std::uint32_t cmdId) = nullptr;
};

void RegisterPaletteMenuExtension(const PaletteMenuExtension& ext) noexcept;
void UnregisterPaletteMenuExtension(const char* name) noexcept;

void Prepare(const wchar_t* ini, bool supported) noexcept;
bool InitializeHooks(void* base) noexcept;
bool InitializeHooks(void* base, const CspProfileV2::ScrollbarHideBinding* binding) noexcept;
bool Available() noexcept;
bool Requested() noexcept;
bool Active() noexcept;
bool SetEnabled(bool enabled) noexcept;
void CommitPreference(bool enabled) noexcept;
void Shutdown() noexcept;
} // namespace ScrollbarHideModule
