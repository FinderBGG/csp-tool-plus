#pragma once
#include <windows.h>
namespace BrushLabPanel {
inline UINT SavedReleaseMessage() noexcept {
    static const UINT value=RegisterWindowMessageW(L"CSP.BrushLab.95cdfbff.SavedCanvasRelease.1");
    return value;
}
bool Show(HWND owner,bool visible=true) noexcept;
HWND EnsureAnchor(HWND owner) noexcept;
void SetSettingsManaged(bool managed) noexcept;
bool ScheduleDeferredCatchup(HWND anchor,bool enable) noexcept;
bool HasPendingDeferredCatchup() noexcept;
void CancelDeferredCatchup() noexcept;
void RefreshIfOpen() noexcept;
void Close() noexcept;
#ifdef BRUSHLAB_PANEL_VIEWPORT_TEST
// Hidden-window fixture only; never compiled into the shipping plugin.
void TestViewport(UINT dpi,const RECT& workArea) noexcept;
#endif
}
