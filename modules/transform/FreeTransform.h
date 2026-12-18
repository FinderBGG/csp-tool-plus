#pragma once

namespace FreeTransform
{
void Install();
bool Available();
void SetEnabled(bool enabled);
// Invoked from TransformVisualNative::HookEnd so FreeTransform_End (0x2d53a20/0x2d5a690)
// is hooked once with zero MinHook collision.
void OnHostEnd() noexcept;
// Invoked from HostCloseProc(WM_DESTROY) outside DLL loader lock to release D3D11 state.
void Shutdown() noexcept;
}
