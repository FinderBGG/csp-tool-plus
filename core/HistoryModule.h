#pragma once

// Companion-owned feature (CSP 5.1.5 history filter):
// Exclude "编辑 → 旋转/翻转画布" (Edit -> Rotate/Flip Canvas) from the visible
// History panel and undo count limit (还原次数上限) while preserving 100% exact
// internal canvas/layer undo consistency.
namespace CspProfileV2 { struct HistoryBinding; }

namespace HistoryModule {

struct Settings {
    bool skipCanvasRotateFlip = false;
};

void Prepare(const wchar_t* ini, bool supported) noexcept;
bool InitializeHooks(void* base) noexcept;
bool InitializeHooks(void* base, const CspProfileV2::HistoryBinding* binding) noexcept;
bool Available() noexcept;
Settings GetSettings() noexcept;
bool SetSkipCanvasRotateFlip(bool enabled) noexcept;
void CommitPreference(bool enabled) noexcept;
void Shutdown() noexcept;

} // namespace HistoryModule
