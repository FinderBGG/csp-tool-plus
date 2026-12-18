#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdint>

namespace NativeFilterPassModule {

bool Initialize(HMODULE companionModule, unsigned char* hostBase, const wchar_t* iniPath);
void Shutdown() noexcept;
bool IsActive() noexcept;
int  InstalledHookCount() noexcept;

} // namespace NativeFilterPassModule
