#pragma once
#include <windows.h>
#include <cstdint>

// Lifetime of this plugin's single modeless panel and its original owner root.
// No fixed panel-slot array, watcher, timer, input hook or native host call.
namespace BrushLabPanelLifetime {
struct Token {
    HWND panel{},root{};DWORD owner{},process{};
    uint64_t creation{},rootEpoch{},panelEpoch{};
};
inline bool Same(const Token& a,const Token& b) noexcept {
    return a.panel==b.panel&&a.root==b.root&&a.owner==b.owner&&a.process==b.process&&
        a.creation==b.creation&&a.rootEpoch==b.rootEpoch&&a.panelEpoch==b.panelEpoch;
}
// Called once from the owned panel's real WM_CREATE. Same live panel is idempotent.
bool Bind(HWND panel) noexcept;
// Called immediately before this plugin creates a new panel. Only an absent
// HWND (before any possible numeric reuse by CreateWindowEx) can close an old
// instance without our own successful DestroyWindow return.
bool BeforeCreate(HWND root) noexcept;
// Wraps actual DestroyWindow; it does not synthesize NCDESTROY or input.
bool Destroy(HWND panel) noexcept;
bool Current(HWND panel,Token&) noexcept;
bool RootLive(const Token&) noexcept;
// Requires an actual successful owned DestroyWindow or confirmed absence
// before the next CreateWindowEx. A delivered NCDESTROY alone is insufficient.
bool ClosedBefore(const Token& previous,const Token& current) noexcept;
}
