#pragma once
#include <cstdint>
#include <cwctype>
#include <vector>

namespace MixPalette {

enum class Action : uint8_t {
    None = 0,
    Undo,
    Redo,
    Clear,
    Fill,
    ZoomIn,
    ZoomOut,
    ResetView,
};

struct CommandAtomIds {
    uint32_t undo = 0;          // "undo" (0x5568d90)
    uint32_t redo = 0;          // "redo" (0x5568db8)
    uint32_t clear = 0;         // "clear" (0x5568e58)
    uint32_t fill = 0;          // "editpaint" (0x53ecd98)
    uint32_t zoomIn = 0;        // "viewzoomin" (0x53f4818)
    uint32_t zoomInAlt = 0;     // "viewzoomin" (0x559c098)
    uint32_t zoomOut = 0;       // "viewzoomout" (0x53f4840)
    uint32_t zoomOutAlt = 0;    // "viewzoomout" (0x559c0c0)
    uint32_t viewReset = 0;     // "viewreset" (0x53f48e0)
    uint32_t viewWholeSize = 0; // "viewwholesize" (0x53f48b8)
    uint32_t viewPixelSize = 0; // "viewpixelsize" (0x53f4868)
    uint32_t viewFitting = 0;   // "viewfitting" (0x53f4908)
};

inline Action ClassifyCommand(uint32_t atomId, const CommandAtomIds& ids) noexcept {
    if (atomId == 0) return Action::None;
    if (ids.undo && atomId == ids.undo) return Action::Undo;
    if (ids.redo && atomId == ids.redo) return Action::Redo;
    if (ids.clear && atomId == ids.clear) return Action::Clear;
    if (ids.fill && atomId == ids.fill) return Action::Fill;
    if ((ids.zoomIn && atomId == ids.zoomIn) || (ids.zoomInAlt && atomId == ids.zoomInAlt))
        return Action::ZoomIn;
    if ((ids.zoomOut && atomId == ids.zoomOut) || (ids.zoomOutAlt && atomId == ids.zoomOutAlt))
        return Action::ZoomOut;
    if ((ids.viewReset && atomId == ids.viewReset) ||
        (ids.viewWholeSize && atomId == ids.viewWholeSize) ||
        (ids.viewPixelSize && atomId == ids.viewPixelSize) ||
        (ids.viewFitting && atomId == ids.viewFitting))
        return Action::ResetView;
    return Action::None;
}

struct HitTestInput {
    bool viewVisible = false;
    bool canvasViewVisible = false;
    bool hwndValid = false;
    bool hwndVisible = false;
    bool hwndEnabled = false;
    bool hwndIconic = false;
    bool occludedByOtherWindow = false;
    bool textInputFocused = false;
    int32_t cursorX = 0;
    int32_t cursorY = 0;
    int32_t rectLeft = 0;
    int32_t rectTop = 0;
    int32_t rectRight = 0;
    int32_t rectBottom = 0;
};

inline bool PointInRect(int32_t x, int32_t y, int32_t left, int32_t top, int32_t right, int32_t bottom) noexcept {
    if (right <= left || bottom <= top) return false;
    return x >= left && x < right && y >= top && y < bottom;
}

inline bool ShouldRouteToMixPalette(
    bool featureActive,
    bool modalBlocked,
    int reentryDepth,
    int dispatchDepth,
    const HitTestInput& hit) noexcept
{
    if (!featureActive || modalBlocked || reentryDepth > 0 || dispatchDepth > 0) return false;
    if (!hit.viewVisible || !hit.canvasViewVisible) return false;
    if (!hit.hwndValid || !hit.hwndVisible || !hit.hwndEnabled || hit.hwndIconic) return false;
    if (hit.occludedByOtherWindow || hit.textInputFocused) return false;
    return PointInRect(hit.cursorX, hit.cursorY, hit.rectLeft, hit.rectTop, hit.rectRight, hit.rectBottom);
}

struct DispatchDecision {
    bool intercept = false;
    bool executeAction = false;
    bool queryEnabled = false;
    Action action = Action::None;
};

// When cursor/pen is inside the Color Mixing palette and the command is one of
// the unified mini-canvas actions, always intercept so an exhausted stack (e.g.,
// pressing Ctrl+Z past step 0 of the mixing pad) never silently leaks onto the
// main illustration canvas.
inline DispatchDecision EvaluateCommandDispatch(
    Action action,
    bool inMixPalette,
    bool isQuery,
    bool actionCanRun) noexcept
{
    DispatchDecision d{};
    if (action == Action::None || !inMixPalette) return d;
    d.intercept = true;
    d.action = action;
    d.queryEnabled = actionCanRun;
    d.executeAction = (!isQuery) && actionCanRun;
    return d;
}

inline bool EqualAsciiIgnoreCase(const wchar_t* a, const wchar_t* b) noexcept {
    if (!a || !b) return false;
    while (*a && *b) {
        if (std::towlower(*a) != std::towlower(*b)) return false;
        ++a;
        ++b;
    }
    return *a == L'\0' && *b == L'\0';
}

inline bool StartsWithAsciiIgnoreCase(const wchar_t* s, const wchar_t* prefix) noexcept {
    if (!s || !prefix) return false;
    while (*prefix) {
        if (*s == L'\0' || std::towlower(*s) != std::towlower(*prefix)) return false;
        ++s;
        ++prefix;
    }
    return true;
}

// Never steal Delete / Ctrl+Z / Ctrl+Y when a Win32 text-edit control has focus.
inline bool IsTextInputWindowClass(const wchar_t* className) noexcept {
    if (!className || !*className) return false;
    return EqualAsciiIgnoreCase(className, L"Edit") ||
           EqualAsciiIgnoreCase(className, L"ComboBox") ||
           EqualAsciiIgnoreCase(className, L"Scintilla") ||
           StartsWithAsciiIgnoreCase(className, L"RichEdit") ||
           StartsWithAsciiIgnoreCase(className, L"RICHEDIT");
}

// Tracks live URMixPaletteController* instances (deduplicated, order-preserving).
class ControllerRegistry {
public:
    void Register(uintptr_t ptr) {
        if (!ptr) return;
        for (uintptr_t existing : entries_) {
            if (existing == ptr) return;
        }
        entries_.push_back(ptr);
    }

    void Unregister(uintptr_t ptr) noexcept {
        if (!ptr) return;
        for (size_t i = 0; i < entries_.size(); ++i) {
            if (entries_[i] == ptr) {
                entries_.erase(entries_.begin() + static_cast<ptrdiff_t>(i));
                return;
            }
        }
    }

    void Clear() noexcept {
        entries_.clear();
    }

    // Snapshot live controllers, optionally appending a native singleton fallback
    // if not already present in the tracked list.
    std::vector<uintptr_t> SnapshotWithFallback(uintptr_t fallbackSingleton) const {
        std::vector<uintptr_t> out = entries_;
        if (fallbackSingleton) {
            bool seen = false;
            for (uintptr_t p : out) {
                if (p == fallbackSingleton) {
                    seen = true;
                    break;
                }
            }
            if (!seen) out.push_back(fallbackSingleton);
        }
        return out;
    }

    size_t Size() const noexcept { return entries_.size(); }

private:
    std::vector<uintptr_t> entries_;
};

} // namespace MixPalette
