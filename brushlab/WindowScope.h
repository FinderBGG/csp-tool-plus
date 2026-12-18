#pragma once
#include <windows.h>
#include <atomic>
#include <cwchar>
namespace BrushLabInput {
inline constexpr wchar_t kMainWindowClass[] = L"742DEA58-ED6B-4402-BC11-20DFC6D08040";
inline constexpr wchar_t kCanvasWindowClass[] = L"742DEA58-ED6B-4402-BC11-20DFC6D08040-7BB2F0E3-9D9B-44A7-A305-4E6692276155";
inline std::atomic<bool> gUdmRootCanvasHost{false};
inline void SetUdmRootCanvasHost(bool enabled) noexcept {
    gUdmRootCanvasHost.store(enabled, std::memory_order_relaxed);
}
inline bool IsUdmRootCanvasHost() noexcept {
    return gUdmRootCanvasHost.load(std::memory_order_relaxed);
}
inline bool IsStandardUiChromeCursor(HCURSOR h) noexcept {
    if (!h) return false;
    static const HCURSOR kArrow    = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
    static const HCURSOR kIbeam    = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_IBEAM));
    static const HCURSOR kSizeNwse = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_SIZENWSE));
    static const HCURSOR kSizeNesw = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_SIZENESW));
    static const HCURSOR kSizeWe   = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_SIZEWE));
    static const HCURSOR kSizeNs   = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_SIZENS));
    static const HCURSOR kSizeAll  = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_SIZEALL));
    static const HCURSOR kNo       = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_NO));
    static const HCURSOR kHand     = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_HAND));
    return h == kArrow || h == kIbeam || h == kSizeNwse || h == kSizeNesw ||
           h == kSizeWe || h == kSizeNs || h == kSizeAll || h == kNo || h == kHand;
}
// On UDM 4.0.5 the 2D canvas paints directly on the main root window with no
// dedicated -7BB2F0E3- child HWND. Reject standard UI chrome cursors (arrow,
// splitter resize, I-beam, hand) so docked palettes/toolbars on root are never
// mistaken for the drawing canvas.
inline bool IsUdmRootCanvasActiveCursor() noexcept {
    CURSORINFO ci{};
    ci.cbSize = sizeof(ci);
    if (!GetCursorInfo(&ci)) return true;
    if ((ci.flags & CURSOR_SHOWING) == 0 || !ci.hCursor) return true;
    return !IsStandardUiChromeCursor(ci.hCursor);
}
inline bool IsCanvasWindowMatch(HWND w, HWND root, const wchar_t* cls) noexcept {
    if (!cls) return false;
    if (std::wcscmp(cls, kCanvasWindowClass) == 0) return true;
    if (IsUdmRootCanvasHost() && root && w == root && std::wcscmp(cls, kMainWindowClass) == 0) return true;
    return false;
}
// Follow actual ownership, including owned WS_OVERLAPPED tool windows whose
// GA_ROOTOWNER result does not walk the GW_OWNER relationship on this host.
inline HWND RootOwner(HWND window)noexcept{
    if(!window)return nullptr;
    auto root=GetAncestor(window,GA_ROOT);
    for(unsigned depth=0;root&&depth<16;++depth){
        const auto owner=GetWindow(root,GW_OWNER);if(!owner)return root;
        const auto next=GetAncestor(owner,GA_ROOT);if(next==root)return nullptr;root=next;
    }
    return nullptr;
}
inline HWND CanvasDescendant(HWND window,POINT screen,DWORD owner)noexcept{
    // CSP's own cursor callback sees WindowFromPoint return the main window,
    // while an external caller sees its canvas child. Resolve only this exact
    // root hit, using child Z-order geometry without sending WM_NCHITTEST.
    // Unknown/occluding children are still rejected by the exact class check.
    for(unsigned depth=0;window&&depth<16;++depth){
        POINT local=screen;if(!ScreenToClient(window,&local))return nullptr;
        const auto child=ChildWindowFromPointEx(window,local,CWP_SKIPINVISIBLE|CWP_SKIPDISABLED);
        if(!child||child==window)return window;
        DWORD pid=0;if(!IsChild(window,child)||GetWindowThreadProcessId(child,&pid)!=owner||pid!=GetCurrentProcessId())return nullptr;
        window=child;
    }
    return nullptr;
}
inline bool IsGhostWindowClass(const wchar_t* className)noexcept{
    return className&&className[0]==L'G'&&className[1]==L'h'&&className[2]==L'o'&&
           className[3]==L's'&&className[4]==L't'&&className[5]==L'\0';
}
inline bool IsGhostForRoot(HWND foreground,HWND root)noexcept{
    if(!foreground||!root||foreground==root)return false;
    if(!IsHungAppWindow(root))return false;
    wchar_t cls[32]{};
    if(!GetClassNameW(foreground,cls,32)||!IsGhostWindowClass(cls))return false;
    RECT gr{},rr{};
    if(!GetWindowRect(foreground,&gr)||!GetWindowRect(root,&rr))return false;
    auto absDiff=[](LONG a,LONG b)noexcept->LONG{return a>=b?a-b:b-a;};
    return absDiff(gr.left,rr.left)<=16&&absDiff(gr.top,rr.top)<=16&&
           absDiff(gr.right,rr.right)<=16&&absDiff(gr.bottom,rr.bottom)<=16;
}
inline bool ForegroundBelongsToRoot(HWND foreground,HWND root,bool allowGhost)noexcept{
    if(!foreground||!root)return false;
    if(RootOwner(foreground)==root)return true;
    return allowGhost&&IsGhostForRoot(foreground,root);
}
}
