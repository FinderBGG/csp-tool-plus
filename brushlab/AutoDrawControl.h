#pragma once
#include <windows.h>
#include <cstddef>

// Owner-thread-only control of one external, bounded test helper. This module
// never sends drawing input and never enables an experimental brush mode.
namespace BrushLabAutoDrawControl {
// Nonblocking witness for the external sender, not a security credential.
inline constexpr wchar_t RunningProperty[]=L"CSP.BrushLab.AutoDraw.Running.1";
bool Bind(HWND panel) noexcept;
// False means another COPYDATA protocol; true supplies this protocol's result.
bool HandleCopyData(HWND panel,WPARAM sender,LPARAM data,LRESULT& result) noexcept;
bool ManualToggle(HWND panel,bool on) noexcept;
// An unprepared button requests service work only; Checked remains false.
bool ButtonToggle(HWND panel,bool on) noexcept;
void Poll(HWND panel) noexcept;
void Close(HWND panel) noexcept;
// Admission query only; never creates Ready/Claim or refreshes a deadline.
bool CanPrepareGpu(HWND panel) noexcept;
bool Checked() noexcept;
void StatusText(wchar_t* text,size_t count) noexcept;
}
