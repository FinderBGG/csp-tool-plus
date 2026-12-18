#pragma once
#include <windows.h>

namespace CspProfileV2 { struct ColorPreviewDebounceBinding; }

namespace ColorPreviewDebounceModule {
bool InitializeHooks(void* hostBase) noexcept;
bool InitializeHooks(void* hostBase, const CspProfileV2::ColorPreviewDebounceBinding* binding) noexcept;
void Shutdown() noexcept;
}
