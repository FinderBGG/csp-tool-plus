#pragma once
#include <windows.h>
#include <cstdint>
namespace BrushLabTip {
struct Status {bool enabled=false,ready=false;uint64_t scopes=0,blits=0,replaced=0,fallbacks=0,builds=0,cacheHits=0,boundaryDeferrals=0,invalidations=0,failures=0,hoverInvalidationsSkipped=0;unsigned width=0,height=0;};
struct TelemetrySnapshot {bool enabled=false,ready=false;uint64_t replaced=0,builds=0,cacheHits=0,fallbacks=0,boundaryDeferrals=0,hoverInvalidationsSkipped=0,vectorCutoffBypasses=0;unsigned width=0,height=0;};
bool Install(uintptr_t base)noexcept;
bool SetEnabled(bool enabled,HWND panel,const wchar_t* output)noexcept;
HCURSOR WINAPI SetForHost(HCURSOR requested,decltype(&SetCursor) original)noexcept;
// Handle only USER32's default client cursor selection, never a custom procedure.
bool HandleDefaultCursorMessage(HWND,UINT,WPARAM,LPARAM)noexcept;
// Called only after the original window procedure returned. USER32 can select
// the native class cursor without passing through the host's SetCursor IAT.
void AfterNativeCursorMessage(HWND,UINT,WPARAM,LPARAM)noexcept;
Status GetStatus()noexcept;
TelemetrySnapshot Telemetry()noexcept;
unsigned CurrentScreenDiameterPx()noexcept;
bool Enabled()noexcept;
}
