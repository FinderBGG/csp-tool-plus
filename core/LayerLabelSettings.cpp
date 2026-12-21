#include "CspPlus.h"
#include "LayerLabelStyle.h"
#include "NativeSkin.h"
#include <windowsx.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>
#pragma comment(lib, "gdi32.lib")

namespace {

std::wstring gConfigPath;
SRWLOCK gLock = SRWLOCK_INIT;
LayerLabel::Style gStyle = LayerLabel::DefaultStyle(false);

constexpr wchar_t kSlotEditorClass[] = L"CSPToolPLUS.LayerSlotEditor.2";

COLORREF BlendColor(COLORREF a, COLORREF b, int num, int den) {
    auto mix = [&](int va, int vb) -> BYTE {
        return static_cast<BYTE>(std::clamp((va * (den - num) + vb * num + den / 2) / den, 0, 255));
    };
    return RGB(mix(GetRValue(a), GetRValue(b)), mix(GetGValue(a), GetGValue(b)), mix(GetBValue(a), GetBValue(b)));
}

int ScalePx(int px, int dpi) {
    return MulDiv(px, dpi > 0 ? dpi : 96, 96);
}

bool WriteStagedConfigToTarget(const std::wstring& sourcePath, const std::wstring& targetPath,
    const std::function<bool(const wchar_t*)>& writeSettings, DWORD* lastErrorOut) {
    if (lastErrorOut) *lastErrorOut = ERROR_SUCCESS;
    const auto staged = targetPath + L".cspplus.ll.tmp";
    HANDLE f = CreateFileW(staged.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        if (lastErrorOut) *lastErrorOut = GetLastError();
        return false;
    }
    WORD bom = 0xfeff;
    DWORD written = 0;
    bool ok = WriteFile(f, &bom, 2, &written, nullptr) && written == 2;
    CloseHandle(f);
    std::vector<wchar_t> names(16384, L'\0'), section(32768, L'\0');
    DWORD n = GetPrivateProfileSectionNamesW(names.data(), static_cast<DWORD>(names.size()), sourcePath.c_str());
    if (n >= names.size() - 2) ok = false;
    for (const wchar_t* p = names.data(); ok && *p; p += wcslen(p) + 1) {
        n = GetPrivateProfileSectionW(p, section.data(), static_cast<DWORD>(section.size()), sourcePath.c_str());
        ok = n < section.size() - 2 && WritePrivateProfileSectionW(p, section.data(), staged.c_str());
    }
    ok = ok && writeSettings(staged.c_str());
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, staged.c_str());
    if (ok) {
        if (!MoveFileExW(staged.c_str(), targetPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            if (lastErrorOut) *lastErrorOut = GetLastError();
            ok = false;
        }
    }
    if (!ok) {
        DeleteFileW(staged.c_str());
        return false;
    }
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, targetPath.c_str());
    return true;
}

std::wstring FallbackLocalAppDataConfigPath() {
    std::vector<wchar_t> localApp(32768, L'\0');
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localApp.data(), static_cast<DWORD>(localApp.size()));
    if (!n || n >= localApp.size() - 64) return {};
    std::wstring dir(localApp.data(), n);
    dir += L"\\CSPPlus";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\CSPMOD-Idle.ini";
}

bool SaveConfigFile(const std::function<bool(const wchar_t*)>& writeSettings) {
    DWORD err = ERROR_SUCCESS;
    if (WriteStagedConfigToTarget(gConfigPath, gConfigPath, writeSettings, &err)) return true;
    if (err == ERROR_ACCESS_DENIED || err == ERROR_WRITE_PROTECT) {
        auto fallback = FallbackLocalAppDataConfigPath();
        if (!fallback.empty() && fallback != gConfigPath &&
            WriteStagedConfigToTarget(gConfigPath, fallback, writeSettings, nullptr)) {
            gConfigPath = fallback;
            CspIdleLog("Layer label settings saved to %LOCALAPPDATA%\\CSPPlus\\CSPMOD-Idle.ini.");
            return true;
        }
    }
    CspIdleLog("Layer label settings save failed; live settings unchanged.");
    return false;
}

LayerLabel::Style LoadStyleFromIni(const wchar_t* ini) {
    LayerLabel::Style s = LayerLabel::DefaultStyle(false);
    if (!ini || !*ini) return s;
    s.enabled = GetPrivateProfileIntW(L"LayerLabel", L"Enabled", 0, ini) != 0;
    wchar_t r1[128]{}, r2[128]{}, r3[128]{};
    const DWORD n1 = GetPrivateProfileStringW(L"LayerLabel", L"Row1", L"", r1, static_cast<DWORD>(_countof(r1)), ini);
    const DWORD n2 = GetPrivateProfileStringW(L"LayerLabel", L"Row2", L"", r2, static_cast<DWORD>(_countof(r2)), ini);
    const DWORD n3 = GetPrivateProfileStringW(L"LayerLabel", L"Row3", L"", r3, static_cast<DWORD>(_countof(r3)), ini);
    if (n1 > 0 || n2 > 0 || n3 > 0) {
        s.row1 = LayerLabel::DecodeFieldList(r1);
        s.row2 = LayerLabel::DecodeFieldList(r2);
        s.row3 = LayerLabel::DecodeFieldList(r3);
    }
    wchar_t vis[128]{};
    if (GetPrivateProfileStringW(L"LayerLabel", L"Visible", L"", vis, static_cast<DWORD>(_countof(vis)), ini) > 0) {
        s.visible = LayerLabel::DecodeVisibleMask(vis);
    }
    int sep = GetPrivateProfileIntW(L"LayerLabel", L"Separator", 0, ini);
    if (sep >= 0 && sep < static_cast<int>(LayerLabel::kSeparatorCount))
        s.separator = static_cast<LayerLabel::Separator>(sep);
    s.hideOpacity100 = GetPrivateProfileIntW(L"LayerLabel", L"HideOpacity100", 0, ini) != 0;
    s.hideNormalBlend = GetPrivateProfileIntW(L"LayerLabel", L"HideNormalBlend", 0, ini) != 0;
    s.Normalize();
    return s;
}

struct SlotEditorState {
    LayerLabelUiBridge* ui = nullptr;
    bool hasHotCapsule = false;
    LayerLabel::Field hotCapsule = LayerLabel::Field::Name;
    bool pointerDown = false;
    bool dragging = false;
    LayerLabel::Field dragField = LayerLabel::Field::Name;
    POINT dragStart{};
    POINT dragPos{};
    int dropRow = 0;
    size_t dropIndex = 0;
};

struct LaneGeom {
    RECT lane[LayerLabel::kMaxRows]{};
    RECT track[LayerLabel::kMaxRows]{};
    int capsuleW = 108;
    int capsuleH = 26;
    int capsuleGap = 8;
};

LaneGeom ComputeLaneGeom(int dpi, const RECT& rc) {
    LaneGeom g{};
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    const int gapY = ScalePx(6, dpi);
    const int laneH = (std::max)(ScalePx(24, dpi), (h - gapY * (LayerLabel::kMaxRows - 1)) / LayerLabel::kMaxRows);
    const int labelW = ScalePx(50, dpi);
    for (int r = 0; r < LayerLabel::kMaxRows; ++r) {
        const int top = r * (laneH + gapY);
        const int bot = (r == LayerLabel::kMaxRows - 1) ? h : (top + laneH);
        g.lane[r] = {0, top, w, bot};
        g.track[r] = {labelW, top, w, bot};
    }
    g.capsuleGap = ScalePx(8, dpi);
    const int trackInnerW = (g.track[0].right - g.track[0].left) - ScalePx(16, dpi);
    g.capsuleW = (std::max)(ScalePx(76, dpi), (trackInnerW - g.capsuleGap * 2) / 3);
    g.capsuleH = (std::min)(laneH - ScalePx(8, dpi), ScalePx(26, dpi));
    return g;
}

RECT CapsuleRectFor(int dpi, const LaneGeom& g, int row, size_t index) {
    const RECT& tr = g.track[row];
    const int padX = ScalePx(8, dpi);
    const int top = tr.top + ((tr.bottom - tr.top) - g.capsuleH) / 2;
    const int left = tr.left + padX + static_cast<int>(index) * (g.capsuleW + g.capsuleGap);
    return {left, top, left + g.capsuleW, top + g.capsuleH};
}

RECT CapsuleCheckboxRect(int dpi, const RECT& cap) {
    const int side = ScalePx(13, dpi);
    const int left = cap.left + ScalePx(7, dpi);
    const int top = cap.top + ((cap.bottom - cap.top) - side) / 2;
    return {left, top, left + side, top + side};
}

void DrawCapsuleCheckbox(HDC dc, const LayerLabelUiBridge* ui, const RECT& box, bool enabled, bool checked, COLORREF bgColor) {
    const int side = box.right - box.left;
    HBRUSH fill = CreateSolidBrush(checked && enabled ? ui->accent : bgColor);
    FillRect(dc, &box, fill);
    DeleteObject(fill);
    HBRUSH edge = CreateSolidBrush(enabled ? ui->border : ui->muted);
    FrameRect(dc, &box, edge);
    DeleteObject(edge);
    if (checked) {
        HPEN pen = CreatePen(PS_SOLID, (std::max)(1, side / 8), enabled ? RGB(245, 245, 245) : ui->muted);
        auto old = SelectObject(dc, pen);
        MoveToEx(dc, box.left + side * 22 / 100, box.top + side * 52 / 100, nullptr);
        LineTo(dc, box.left + side * 43 / 100, box.top + side * 74 / 100);
        LineTo(dc, box.left + side * 80 / 100, box.top + side * 28 / 100);
        SelectObject(dc, old);
        DeleteObject(pen);
    }
}

void DrawCapsule(HDC dc, const LayerLabelUiBridge* ui, const RECT& cap, LayerLabel::Field field,
    bool enabled, bool selected, bool hot, bool ghost) {
    const bool visible = ui->draft->IsVisible(field);
    COLORREF fillCol = !enabled ? ui->content
        : ghost ? BlendColor(ui->control, ui->accent, 1, 3)
        : visible ? (hot ? BlendColor(ui->control, ui->text, 1, 10) : ui->control)
        : BlendColor(ui->content, ui->control, 1, 3);
    HBRUSH fill = CreateSolidBrush(fillCol);
    FillRect(dc, &cap, fill);
    DeleteObject(fill);

    COLORREF edgeCol = !enabled ? ui->border
        : (selected || ghost) ? ui->accent
        : hot ? ui->text : ui->border;
    HBRUSH edge = CreateSolidBrush(edgeCol);
    FrameRect(dc, &cap, edge);
    if (enabled && (selected || ghost)) {
        RECT inner = cap;
        InflateRect(&inner, -1, -1);
        FrameRect(dc, &inner, edge);
    }
    DeleteObject(edge);

    const RECT cb = CapsuleCheckboxRect(ui->dpi, cap);
    DrawCapsuleCheckbox(dc, ui, cb, enabled, visible, fillCol);

    RECT labelRc{cb.right + ScalePx(5, ui->dpi), cap.top, cap.right - ScalePx(14, ui->dpi), cap.bottom};
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, (enabled && visible) ? ui->text : ui->muted);
    auto oldFont = SelectObject(dc, ui->font);
    DrawTextW(dc, LayerLabel::FieldDisplayName(field), -1, &labelRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, oldFont);

    // Subtle 6-dot drag grip on right edge
    const COLORREF dotCol = (enabled && visible) ? ui->muted : BlendColor(fillCol, ui->muted, 1, 2);
    HBRUSH dotBrush = CreateSolidBrush(dotCol);
    const int gx = cap.right - ScalePx(10, ui->dpi);
    const int cy = (cap.top + cap.bottom) / 2;
    const int ds = (std::max)(1, ScalePx(2, ui->dpi));
    const int step = (std::max)(2, ScalePx(4, ui->dpi));
    for (int r = -1; r <= 1; ++r) {
        for (int c = 0; c < 2; ++c) {
            RECT d{gx + c * step, cy + r * step - ds / 2, gx + c * step + ds, cy + r * step - ds / 2 + ds};
            FillRect(dc, &d, dotBrush);
        }
    }
    DeleteObject(dotBrush);
}

void ComputeDropTarget(const SlotEditorState* st, const LaneGeom& g, POINT pt, int& outRow, size_t& outIdx) {
    const auto* ui = st->ui;
    const int mid01 = (g.lane[0].bottom + g.lane[1].top) / 2;
    const int mid12 = (g.lane[1].bottom + g.lane[2].top) / 2;
    if (pt.y < mid01) outRow = 0;
    else if (pt.y < mid12) outRow = 1;
    else outRow = 2;

    const auto& vec = ui->draft->RowVec(outRow);
    std::vector<LayerLabel::Field> others;
    for (auto f : vec) if (f != st->dragField) others.push_back(f);
    outIdx = others.size();
    for (size_t i = 0; i < others.size(); ++i) {
        const RECT r = CapsuleRectFor(ui->dpi, g, outRow, i);
        const int centerX = (r.left + r.right) / 2;
        if (pt.x < centerX) {
            outIdx = i;
            break;
        }
    }
}

void PaintSlotEditor(HWND hwnd, HDC dc, const SlotEditorState* st) {
    const auto* ui = st ? st->ui : nullptr;
    if (!ui || !ui->draft || !ui->selectedField) return;
    RECT rc{};
    GetClientRect(hwnd, &rc);
    if (rc.right <= 0 || rc.bottom <= 0) return;

    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = mem ? CreateCompatibleBitmap(dc, rc.right, rc.bottom) : nullptr;
    HDC target = (mem && bmp) ? mem : dc;
    HGDIOBJ oldBmp = (mem && bmp) ? SelectObject(mem, bmp) : nullptr;

    FillRect(target, &rc, ui->bodyBrush);
    const LaneGeom g = ComputeLaneGeom(ui->dpi, rc);
    const bool enabled = ui->draft->enabled && (IsLayerLabelDisplayReady() || CspHost::IsCsp515());
    auto oldFont = SelectObject(target, ui->font);
    SetBkMode(target, TRANSPARENT);

    const bool isEn = CspPlus::UiLanguage::IsEnglish();
    static constexpr const wchar_t* laneLabelsZh[3] = {L"第 1 行", L"第 2 行", L"第 3 行"};
    static constexpr const wchar_t* laneLabelsEn[3] = {L"Line 1", L"Line 2", L"Line 3"};
    static constexpr const wchar_t* laneHintsZh[3] = {
        L"（可拖入此处作为第 1 行）",
        L"（留空则忽略此行，可拖入此处）",
        L"（留空则仅显示前两行，可拖入此处）"
    };
    static constexpr const wchar_t* laneHintsEn[3] = {
        L"(Drop here for Line 1)",
        L"(Empty = omit this line; drop here)",
        L"(Empty = 2 lines only; drop here)"
    };
    const auto* laneLabels = isEn ? laneLabelsEn : laneLabelsZh;
    const auto* laneHints = isEn ? laneHintsEn : laneHintsZh;
    for (int row = 0; row < LayerLabel::kMaxRows; ++row) {
        RECT lr{0, g.lane[row].top, g.track[row].left - ScalePx(4, ui->dpi), g.lane[row].bottom};
        SetTextColor(target, enabled ? ui->text : ui->muted);
        DrawTextW(target, laneLabels[row], -1, &lr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        const bool isDropLane = st->dragging && st->dropRow == row;
        COLORREF trackFill = isDropLane ? BlendColor(ui->panel, ui->accent, 1, 5) : ui->panel;
        HBRUSH tb = CreateSolidBrush(trackFill);
        FillRect(target, &g.track[row], tb);
        DeleteObject(tb);
        HBRUSH te = CreateSolidBrush(isDropLane ? ui->accent : ui->border);
        FrameRect(target, &g.track[row], te);
        DeleteObject(te);

        const auto& vec = ui->draft->RowVec(row);
        std::vector<LayerLabel::Field> display;
        for (auto f : vec) {
            if (st->dragging && f == st->dragField) continue;
            display.push_back(f);
        }

        if (display.empty()) {
            RECT hint = g.track[row];
            InflateRect(&hint, -ScalePx(8, ui->dpi), 0);
            SetTextColor(target, ui->muted);
            DrawTextW(target, laneHints[row], -1, &hint, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        } else {
            for (size_t i = 0; i < display.size(); ++i) {
                const auto f = display[i];
                const RECT cap = CapsuleRectFor(ui->dpi, g, row, i);
                const bool sel = (f == *ui->selectedField);
                const bool hot = !st->dragging && st->hasHotCapsule && (f == st->hotCapsule);
                DrawCapsule(target, ui, cap, f, enabled, sel, hot, false);
            }
        }

        if (isDropLane) {
            const int padX = ScalePx(8, ui->dpi);
            const int barX = g.track[row].left + padX + static_cast<int>(st->dropIndex) * (g.capsuleW + g.capsuleGap) - g.capsuleGap / 2;
            const int barW = (std::max)(2, ScalePx(3, ui->dpi));
            RECT bar{barX - barW / 2, g.track[row].top + ScalePx(4, ui->dpi), barX - barW / 2 + barW, g.track[row].bottom - ScalePx(4, ui->dpi)};
            HBRUSH bb = CreateSolidBrush(ui->accent);
            FillRect(target, &bar, bb);
            DeleteObject(bb);
        }
    }

    if (st->dragging && enabled) {
        const int left = std::clamp(static_cast<int>(st->dragPos.x) - g.capsuleW / 2, 0, (std::max)(0, static_cast<int>(rc.right) - g.capsuleW));
        const int top = std::clamp(static_cast<int>(st->dragPos.y) - g.capsuleH / 2, 0, (std::max)(0, static_cast<int>(rc.bottom) - g.capsuleH));
        RECT ghost{left, top, left + g.capsuleW, top + g.capsuleH};
        DrawCapsule(target, ui, ghost, st->dragField, true, true, false, true);
    }

    SelectObject(target, oldFont);

    if (mem && bmp) {
        BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, oldBmp);
    }
    if (bmp) DeleteObject(bmp);
    if (mem) DeleteDC(mem);
}

void NotifyHostChanged(const LayerLabelUiBridge* ui) {
    if (ui && ui->onChanged && ui->hostDialog) {
        ui->onChanged(ui->hostDialog, ui->userData);
    }
}

LRESULT CALLBACK SlotEditorProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<SlotEditorState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        auto* alloc = new SlotEditorState{};
        alloc->ui = reinterpret_cast<LayerLabelUiBridge*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(alloc));
        return TRUE;
    }
    if (msg == WM_NCDESTROY) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        delete st;
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    if (!st || !st->ui || !st->ui->draft || !st->ui->selectedField) return DefWindowProcW(hwnd, msg, wp, lp);
    auto* ui = st->ui;
    const bool editable = ui->draft->enabled && (IsLayerLabelDisplayReady() || CspHost::IsCsp515());

    auto hitTestCapsule = [&](POINT pt, LayerLabel::Field& outField, bool& onCheckbox) -> bool {
        RECT rc{};
        GetClientRect(hwnd, &rc);
        const LaneGeom g = ComputeLaneGeom(ui->dpi, rc);
        for (int row = 0; row < LayerLabel::kMaxRows; ++row) {
            const auto& vec = ui->draft->RowVec(row);
            for (size_t i = 0; i < vec.size(); ++i) {
                const RECT cap = CapsuleRectFor(ui->dpi, g, row, i);
                if (PtInRect(&cap, pt)) {
                    outField = vec[i];
                    const RECT cb = CapsuleCheckboxRect(ui->dpi, cap);
                    RECT cbHit = cb;
                    InflateRect(&cbHit, ScalePx(3, ui->dpi), ScalePx(4, ui->dpi));
                    onCheckbox = PtInRect(&cbHit, pt) != FALSE;
                    return true;
                }
            }
        }
        return false;
    };

    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        PaintSlotEditor(hwnd, dc, st);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_PRINTCLIENT:
        PaintSlotEditor(hwnd, reinterpret_cast<HDC>(wp), st);
        return 0;
    case WM_LBUTTONDOWN: {
        if (!editable) return 0;
        SetFocus(hwnd);
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        LayerLabel::Field hit{};
        bool onCheckbox = false;
        if (hitTestCapsule(pt, hit, onCheckbox)) {
            *ui->selectedField = hit;
            if (onCheckbox) {
                if (!ui->draft->ToggleVisible(hit)) {
                    if (ui->statusText) *ui->statusText = CspPlus::UiLanguage::Pick(L"至少保留一项显示，不能隐藏最后一个可见项。", L"At least one field must stay visible.");
                } else {
                    if (ui->statusText) *ui->statusText = CspPlus::UiLanguage::Pick(L"拖拽标签可调整顺序或换行（支持 1~3 行），双击重命名仍编辑原图层名。", L"Drag chips to reorder or move across 1–3 lines; double-click still renames the layer.");
                }
                NotifyHostChanged(ui);
            } else {
                st->pointerDown = true;
                st->dragging = false;
                st->dragField = hit;
                st->dragStart = pt;
                st->dragPos = pt;
                SetCapture(hwnd);
                NotifyHostChanged(ui);
            }
        }
        return 0;
    }
    case WM_MOUSEMOVE: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (st->pointerDown && editable) {
            st->dragPos = pt;
            const int threshold = ScalePx(4, ui->dpi);
            if (!st->dragging && (std::abs(pt.x - st->dragStart.x) >= threshold || std::abs(pt.y - st->dragStart.y) >= threshold)) {
                st->dragging = true;
            }
            if (st->dragging) {
                RECT rc{};
                GetClientRect(hwnd, &rc);
                const LaneGeom g = ComputeLaneGeom(ui->dpi, rc);
                ComputeDropTarget(st, g, pt, st->dropRow, st->dropIndex);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        if (editable) {
            LayerLabel::Field hit{};
            bool onCb = false;
            const bool found = hitTestCapsule(pt, hit, onCb);
            if (found != st->hasHotCapsule || (found && hit != st->hotCapsule)) {
                st->hasHotCapsule = found;
                if (found) st->hotCapsule = hit;
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (st->hasHotCapsule) {
            st->hasHotCapsule = false;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP:
        if (st->pointerDown) {
            const bool wasDragging = st->dragging;
            const auto field = st->dragField;
            const int row = st->dropRow;
            const size_t idx = st->dropIndex;
            st->pointerDown = false;
            st->dragging = false;
            if (GetCapture() == hwnd) ReleaseCapture();
            if (wasDragging) {
                ui->draft->MoveField(field, row, idx);
                if (ui->statusText) *ui->statusText = CspPlus::UiLanguage::Pick(L"拖拽标签可调整顺序或换行（支持 1~3 行），双击重命名仍编辑原图层名。", L"Drag chips to reorder or move across 1–3 lines; double-click still renames the layer.");
                NotifyHostChanged(ui);
            } else {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (st->pointerDown || st->dragging) {
            st->pointerDown = false;
            st->dragging = false;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_KEYDOWN:
        if (!editable) break;
        if (wp == VK_LEFT && ui->draft->MoveLeft(*ui->selectedField)) { NotifyHostChanged(ui); return 0; }
        if (wp == VK_RIGHT && ui->draft->MoveRight(*ui->selectedField)) { NotifyHostChanged(ui); return 0; }
        if (wp == VK_UP && ui->draft->MoveUp(*ui->selectedField)) { NotifyHostChanged(ui); return 0; }
        if (wp == VK_DOWN && ui->draft->MoveDown(*ui->selectedField)) { NotifyHostChanged(ui); return 0; }
        if (wp == VK_SPACE) {
            if (!ui->draft->ToggleVisible(*ui->selectedField) && ui->statusText)
                *ui->statusText = CspPlus::UiLanguage::Pick(L"至少保留一项显示，不能隐藏最后一个可见项。", L"At least one field must stay visible.");
            NotifyHostChanged(ui);
            return 0;
        }
        break;
    case WM_GETDLGCODE:
        return DLGC_WANTARROWS;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

void InitializeLayerLabelSettings(HMODULE, void*, const wchar_t* ini) {
    gConfigPath = ini ? ini : L"";
    const auto loaded = LoadStyleFromIni(ini);
    AcquireSRWLockExclusive(&gLock);
    gStyle = loaded;
    gStyle.generation = 1;
    ReleaseSRWLockExclusive(&gLock);
    CspIdleLog(loaded.enabled ? "Loaded layer label style: custom layout enabled." : "Loaded layer label style: default CSP layout (disabled).");
}

LayerLabel::Style GetLayerLabelStyle() {
    AcquireSRWLockShared(&gLock);
    auto copy = gStyle;
    ReleaseSRWLockShared(&gLock);
    return copy;
}

bool SaveLayerLabelStyle(const LayerLabel::Style& input) {
    LayerLabel::Style clean = input;
    clean.Normalize();
    const auto r1 = LayerLabel::EncodeFieldList(clean.row1);
    const auto r2 = LayerLabel::EncodeFieldList(clean.row2);
    const auto r3 = LayerLabel::EncodeFieldList(clean.row3);
    const auto vis = LayerLabel::EncodeVisibleMask(clean.visible);
    const auto sep = std::to_wstring(static_cast<int>(clean.separator));
    if (!SaveConfigFile([&](const wchar_t* path) {
        return WritePrivateProfileStringW(L"LayerLabel", L"Enabled", clean.enabled ? L"1" : L"0", path) &&
               WritePrivateProfileStringW(L"LayerLabel", L"Row1", r1.c_str(), path) &&
               WritePrivateProfileStringW(L"LayerLabel", L"Row2", r2.c_str(), path) &&
               WritePrivateProfileStringW(L"LayerLabel", L"Row3", r3.c_str(), path) &&
               WritePrivateProfileStringW(L"LayerLabel", L"Visible", vis.c_str(), path) &&
               WritePrivateProfileStringW(L"LayerLabel", L"Separator", sep.c_str(), path) &&
               WritePrivateProfileStringW(L"LayerLabel", L"HideOpacity100", clean.hideOpacity100 ? L"1" : L"0", path) &&
               WritePrivateProfileStringW(L"LayerLabel", L"HideNormalBlend", clean.hideNormalBlend ? L"1" : L"0", path);
    })) {
        return false;
    }
    AcquireSRWLockExclusive(&gLock);
    const uint32_t nextGen = gStyle.generation + 1;
    gStyle = clean;
    gStyle.generation = nextGen;
    ReleaseSRWLockExclusive(&gLock);
    CspIdleLog(clean.enabled ? "Saved layer label style: custom layout enabled." : "Saved layer label style: original CSP layout restored.");
    RequestLayerListRepaint();
    return true;
}

const wchar_t* EnsureLayerLabelSlotEditorClass(HMODULE self) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSW wc{};
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = SlotEditorProc;
        wc.hInstance = self;
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        wc.lpszClassName = kSlotEditorClass;
        if (RegisterClassW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) registered = true;
    }
    return kSlotEditorClass;
}

void DrawLayerLabelPreview(const DRAWITEMSTRUCT* d, const LayerLabelUiBridge* ui) {
    if (!d || !ui || !ui->draft) return;
    HDC dc = d->hDC;
    RECT rc = d->rcItem;
    const int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return;

    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = mem ? CreateCompatibleBitmap(dc, w, h) : nullptr;
    HDC target = (mem && bmp) ? mem : dc;
    HGDIOBJ oldBmp = (mem && bmp) ? SelectObject(mem, bmp) : nullptr;

    RECT local{0, 0, w, h};
    HBRUSH bgBr = CreateSolidBrush(ui->panel);
    FillRect(target, &local, bgBr);
    DeleteObject(bgBr);

    const bool isEn = CspPlus::UiLanguage::IsEnglish();
    SetBkMode(target, TRANSPARENT);
    if (!(IsLayerLabelDisplayReady() || CspHost::IsCsp515())) {
        auto oldF = SelectObject(target, ui->font);
        SetTextColor(target, ui->muted);
        DrawTextW(target, isEn ? L"Custom layer label layout is not supported on this host" : L"当前宿主版本暂不支持图层文字自定义排列", -1, &local, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(target, oldF);
    } else if (!ui->draft->enabled) {
        auto oldF = SelectObject(target, ui->font);
        SetTextColor(target, ui->muted);
        DrawTextW(target, isEn ? L"Using default host layer label layout (custom disabled)" : L"使用 CSP 默认的图层文字排列（未开启自定义）", -1, &local, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(target, oldF);
    } else {
        struct Sample {
            const wchar_t* name;
            int opacity;
            int blendId;
            const wchar_t* blendName;
            bool selected;
            COLORREF swatch;
        };
        static constexpr Sample samplesZh[3] = {
            {L"线稿", 100, 0, L"正常", false, RGB(40, 40, 40)},
            {L"二分阴影", 65, 2, L"正片叠底", true, RGB(92, 108, 152)},
            {L"超长名称图层测试_最终版_v2", 40, 12, L"发光减淡", false, RGB(224, 178, 96)}
        };
        static constexpr Sample samplesEn[3] = {
            {L"Lineart", 100, 0, L"Normal", false, RGB(40, 40, 40)},
            {L"Cel Shadow", 65, 2, L"Multiply", true, RGB(92, 108, 152)},
            {L"LongLayerName_Final_v2", 40, 12, L"Glow Dodge", false, RGB(224, 178, 96)}
        };
        const Sample* samples = isEn ? samplesEn : samplesZh;
        const int rowH = (h - 2) / 3;
        HBRUSH divBrush = CreateSolidBrush(BlendColor(ui->panel, ui->border, 1, 2));
        HBRUSH selBrush = CreateSolidBrush(BlendColor(ui->panel, ui->accent, 2, 5));
        HBRUSH lightSq = CreateSolidBrush(RGB(232, 232, 232));
        HBRUSH darkSq = CreateSolidBrush(RGB(192, 192, 192));
        HBRUSH thumbEdge = CreateSolidBrush(ui->border);

        for (int i = 0; i < 3; ++i) {
            RECT rowRc{1, 1 + i * rowH, w - 1, (i == 2) ? (h - 1) : (1 + (i + 1) * rowH)};
            if (samples[i].selected) FillRect(target, &rowRc, selBrush);
            if (i > 0) {
                RECT line{1, rowRc.top, w - 1, rowRc.top + 1};
                FillRect(target, &line, divBrush);
            }
            const int eyeSize = ScalePx(10, ui->dpi);
            const int eyeX = ScalePx(8, ui->dpi);
            const int eyeY = rowRc.top + ((rowRc.bottom - rowRc.top) - eyeSize) / 2;
            RECT eyeRc{eyeX, eyeY, eyeX + eyeSize, eyeY + eyeSize};
            FrameRect(target, &eyeRc, thumbEdge);
            RECT pupil{eyeX + eyeSize / 3, eyeY + eyeSize / 3, eyeX + eyeSize - eyeSize / 3, eyeY + eyeSize - eyeSize / 3};
            HBRUSH pbr = CreateSolidBrush(ui->text);
            FillRect(target, &pupil, pbr);
            DeleteObject(pbr);

            const int thSize = (std::min)(static_cast<int>(rowRc.bottom - rowRc.top) - ScalePx(6, ui->dpi), ScalePx(24, ui->dpi));
            const int thX = eyeX + eyeSize + ScalePx(8, ui->dpi);
            const int thY = rowRc.top + ((rowRc.bottom - rowRc.top) - thSize) / 2;
            const int cell = (std::max)(3, thSize / 4);
            for (int cy = 0; cy < thSize; cy += cell) {
                for (int cx = 0; cx < thSize; cx += cell) {
                    RECT sq{thX + cx, thY + cy, (std::min)(thX + thSize, thX + cx + cell), (std::min)(thY + thSize, thY + cy + cell)};
                    FillRect(target, &sq, (((cx / cell) + (cy / cell)) & 1) ? darkSq : lightSq);
                }
            }
            RECT strokeDot{thX + thSize / 4, thY + thSize / 3, thX + thSize * 3 / 4, thY + thSize * 2 / 3};
            HBRUSH sw = CreateSolidBrush(samples[i].swatch);
            FillRect(target, &strokeDot, sw);
            DeleteObject(sw);
            RECT thRc{thX, thY, thX + thSize, thY + thSize};
            FrameRect(target, &thRc, thumbEdge);

            LayerLabel::RowInput in{};
            in.name = samples[i].name;
            in.hasOpacity = true;
            in.opacityPercent = samples[i].opacity;
            in.hasBlendMode = true;
            in.blendModeId = samples[i].blendId;
            in.blendModeName = samples[i].blendName;
            const auto lines = LayerLabel::FormatRow(*ui->draft, in, true);

            RECT textRc{thX + thSize + ScalePx(8, ui->dpi), rowRc.top + ScalePx(1, ui->dpi), w - ScalePx(10, ui->dpi), rowRc.bottom - ScalePx(1, ui->dpi)};
            const bool darkBg = GetRValue(ui->panel) < 128;
            const COLORREF rowPrimary = samples[i].selected ? (darkBg ? RGB(248, 248, 248) : RGB(20, 24, 32)) : ui->text;
            const COLORREF rowSecondary = samples[i].selected ? (darkBg ? RGB(222, 230, 245) : RGB(52, 62, 78)) : ui->muted;

            HFONT chosenFont = lines.isThreeLine()
                ? (ui->tinyFont ? ui->tinyFont : (ui->smallFont ? ui->smallFont : ui->font))
                : (ui->smallFont ? ui->smallFont : ui->font);
            auto oldFont = SelectObject(target, chosenFont);
            if (lines.isThreeLine()) {
                const int th = textRc.bottom - textRc.top;
                const int y0 = textRc.top;
                const int y1 = textRc.top + th / 3;
                const int y2 = textRc.top + (th * 2) / 3;
                const int y3 = textRc.bottom;
                RECT r0{textRc.left, y0, textRc.right, y1};
                RECT r1{textRc.left, y1, textRc.right, y2};
                RECT r2{textRc.left, y2, textRc.right, y3};
                SetTextColor(target, lines.line1ContainsName ? rowPrimary : rowSecondary);
                DrawTextW(target, lines.line1.c_str(), -1, &r0, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                SetTextColor(target, lines.line2ContainsName ? rowPrimary : rowSecondary);
                DrawTextW(target, lines.line2.c_str(), -1, &r1, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                SetTextColor(target, lines.line3ContainsName ? rowPrimary : rowSecondary);
                DrawTextW(target, lines.line3.c_str(), -1, &r2, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            } else if (lines.isTwoLine()) {
                const int mid = (textRc.top + textRc.bottom) / 2;
                RECT topLine{textRc.left, textRc.top, textRc.right, mid};
                RECT botLine{textRc.left, mid, textRc.right, textRc.bottom};
                SetTextColor(target, lines.line1ContainsName ? rowPrimary : rowSecondary);
                DrawTextW(target, lines.line1.c_str(), -1, &topLine, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                SetTextColor(target, lines.line2ContainsName ? rowPrimary : rowSecondary);
                DrawTextW(target, lines.line2.c_str(), -1, &botLine, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            } else {
                SetTextColor(target, rowPrimary);
                DrawTextW(target, lines.line1.c_str(), -1, &textRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            }
            SelectObject(target, oldFont);
        }
        DeleteObject(divBrush);
        DeleteObject(selBrush);
        DeleteObject(lightSq);
        DeleteObject(darkSq);
        DeleteObject(thumbEdge);
    }

    HBRUSH borderBr = CreateSolidBrush(ui->border);
    FrameRect(target, &local, borderBr);
    DeleteObject(borderBr);

    if (mem && bmp) {
        BitBlt(dc, rc.left, rc.top, w, h, mem, 0, 0, SRCCOPY);
        SelectObject(mem, oldBmp);
    }
    if (bmp) DeleteObject(bmp);
    if (mem) DeleteDC(mem);
}

void ShowLayerLabelStyle() {
    ShowSettingsPage(SettingsPage::LayerLabel);
}
