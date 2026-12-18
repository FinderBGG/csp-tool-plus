#pragma once
/*
 * BatchProgressWindow.h — Clean-Room Pure Win32 Non-Yielding Progress Overlay
 *
 * Renders batch progress using direct GDI WM_PAINT / UpdateWindow without
 * pumping the host message loop, preserving synchronous transaction safety.
 * Zero third-party UI libraries.
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>

#include "CspPlusCoreApi.h"

namespace CspPlusEffects {

class BatchProgressWindow {
public:
    BatchProgressWindow() = default;
    BatchProgressWindow(const BatchProgressWindow&) = delete;
    BatchProgressWindow& operator=(const BatchProgressWindow&) = delete;
    ~BatchProgressWindow() { Close(); }

    void Open(HWND owner, uint32_t totalLayers) noexcept {
        Close();
        if (!owner || !IsWindow(owner) || totalLayers == 0) return;

        total_ = totalLayers;
        current_ = 0;
        colors_ = CspPlus::CspPlusHost::GetNativeThemeColors();
        statusText_ = L"\x6b63\x5728\x51c6\x5907\x5e94\x7528\x540e\x671f\x6548\x679c...";

        HINSTANCE hInst = CspPlus::CspPlusHooks::GetCoreModule();
        if (!hInst) hInst = GetModuleHandleW(nullptr);
        EnsureClassRegistered(hInst);

        RECT ownerRect{};
        GetWindowRect(owner, &ownerRect);
        constexpr int kWidth = 380;
        constexpr int kHeight = 112;
        const int x = ownerRect.left + ((ownerRect.right - ownerRect.left) - kWidth) / 2;
        const int y = ownerRect.top + ((ownerRect.bottom - ownerRect.top) - kHeight) / 2;

        hwnd_ = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
            kClassName,
            L"CSP+ \x6279\x91cf\x5e94\x7528\x540e\x671f\x7ec4",
            WS_POPUP | WS_CAPTION | WS_BORDER | WS_VISIBLE,
            x, y, kWidth, kHeight,
            owner, nullptr, hInst, this);
        if (hwnd_) {
            ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
            UpdateWindow(hwnd_);
        }
    }

    void Update(uint32_t currentLayer, uint32_t totalLayers, const std::wstring& layerName) noexcept {
        current_ = currentLayer;
        total_ = totalLayers;
        if (!hwnd_ || !IsWindow(hwnd_)) return;
        wchar_t header[128]{};
        swprintf_s(header, L"\x6b63\x5728\x5904\x7406\x56fe\x5c42 %u / %u", currentLayer, totalLayers);
        statusText_ = header;
        if (!layerName.empty()) {
            statusText_ += L": ";
            statusText_ += layerName.substr(0, 48);
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
        // Synchronous paint only — never pumps WM_COMMAND/input messages.
        UpdateWindow(hwnd_);
    }

    void Close() noexcept {
        if (hwnd_) {
            if (IsWindow(hwnd_)) DestroyWindow(hwnd_);
            hwnd_ = nullptr;
        }
    }

private:
    static constexpr const wchar_t* kClassName = L"CspPlusEffectsBatchProgressWnd";

    static void EnsureClassRegistered(HINSTANCE hInst) noexcept {
        static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
        InitOnceExecuteOnce(&once, [](PINIT_ONCE, PVOID param, PVOID*) -> BOOL {
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.lpfnWndProc = &BatchProgressWindow::WndProc;
            wc.hInstance = static_cast<HINSTANCE>(param);
            wc.hCursor = LoadCursorW(nullptr, IDC_WAIT);
            wc.lpszClassName = kClassName;
            RegisterClassExW(&wc);
            return TRUE;
        }, hInst, nullptr);
    }

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }
        auto* self = reinterpret_cast<BatchProgressWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_PAINT && self) {
            self->OnPaint(hwnd);
            return 0;
        }
        if (msg == WM_ERASEBKGND) {
            return 1;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    void OnPaint(HWND hwnd) noexcept {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        if (!hdc) return;

        RECT rc{};
        GetClientRect(hwnd, &rc);
        HBRUSH bgBrush = CreateSolidBrush(colors_.panelBg);
        FillRect(hdc, &rc, bgBrush);
        DeleteObject(bgBrush);

        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, colors_.textPrimary);
        HFONT font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
        HGDIOBJ oldFont = SelectObject(hdc, font);

        RECT textRc = {14, 14, rc.right - 14, 40};
        DrawTextW(hdc, statusText_.c_str(), -1, &textRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        RECT barOuter = {14, 46, rc.right - 14, 66};
        HBRUSH trackBrush = CreateSolidBrush(colors_.controlBg);
        FillRect(hdc, &barOuter, trackBrush);
        DeleteObject(trackBrush);

        HBRUSH borderBrush = CreateSolidBrush(colors_.border);
        FrameRect(hdc, &barOuter, borderBrush);
        DeleteObject(borderBrush);

        if (total_ > 0 && current_ > 0) {
            const uint32_t clamped = (std::min)(current_, total_);
            const int innerW = (barOuter.right - barOuter.left) - 2;
            const int fillW = static_cast<int>((static_cast<uint64_t>(innerW) * clamped) / total_);
            if (fillW > 0) {
                RECT fillRc = {barOuter.left + 1, barOuter.top + 1, barOuter.left + 1 + fillW, barOuter.bottom - 1};
                HBRUSH accentBrush = CreateSolidBrush(colors_.accent);
                FillRect(hdc, &fillRc, accentBrush);
                DeleteObject(accentBrush);
            }
        }

        SelectObject(hdc, oldFont);
        EndPaint(hwnd, &ps);
    }

    HWND hwnd_ = nullptr;
    uint32_t current_ = 0;
    uint32_t total_ = 0;
    std::wstring statusText_;
    CspPlus::NativeThemeColors colors_{};
};

} // namespace CspPlusEffects
