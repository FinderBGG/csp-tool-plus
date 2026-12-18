#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "ui/picker_model.h"
#include <array>
#include <atomic>
#include <vector>

namespace vhsv::ui {
struct ViewState {bool active=false;VHsv value{};std::uint64_t revision=0;};
struct Palette {COLORREF background=RGB(53,53,53),text=RGB(225,225,225),border=RGB(105,105,105);};
using ReadState=ViewState(*)(void*)noexcept;
using WriteColor=bool(*)(void*,VHsv,std::uint64_t)noexcept;
using Closed=void(*)(void*)noexcept;
// An owned modeless window, not a CSP dock-panel replacement.
class PickerWindow {
public:
    static constexpr UINT refresh_message=WM_APP+0x251;
    PickerWindow(void* owner,ReadState read,WriteColor write,Closed closed,std::uintptr_t host_base);
    ~PickerWindow();
    PickerWindow(const PickerWindow&)=delete;
    bool show(HWND host,HINSTANCE module);
    void destroy()noexcept;
    void notify()noexcept;
    HWND handle()const{return hwnd_;}
    static void paint(HDC dc,int dpi,VHsv value,bool active,Palette colors,bool inputs,
                      const wchar_t* status=nullptr);
private:
    HWND hwnd_=nullptr;
    HINSTANCE module_=nullptr;
    std::array<HWND,3> edits_{};
    HFONT font_=nullptr;
    HBRUSH background_=nullptr;
    Palette colors_{};
    int dpi_=96;
    void* owner_;ReadState read_;WriteColor write_;Closed closed_;std::uintptr_t host_base_;
    ViewState state_{};
    VHsv draft_{};
    Part drag_=Part::None;
    std::uint64_t drag_revision_=0;
    std::array<std::uint64_t,3> edit_revision_{};
    std::array<bool,3> dirty_{};
    bool updating_=false,committing_=false,destroying_=false;
    std::atomic<bool> notify_pending_{false};
    const wchar_t* status_=nullptr;
    int px(double dip)const;
    void setup_controls();
    void refresh(bool force=false);
    void texts();
    void theme();
    void commit_edit(int index);
    void commit(VHsv value,std::uint64_t revision);
    static LRESULT CALLBACK proc(HWND,UINT,WPARAM,LPARAM)noexcept;
    static LRESULT CALLBACK edit_proc(HWND,UINT,WPARAM,LPARAM,UINT_PTR,DWORD_PTR)noexcept;
    LRESULT message(UINT,WPARAM,LPARAM);
};
}
