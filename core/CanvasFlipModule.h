#pragma once
#include <cstdint>

struct NativeShared;
namespace CspProfileV2 { struct CanvasFlipBinding; }

// Companion-owned feature (CSP 5.1.5+ smart in-place / brush-centered canvas flip);
// Companion feature bit kept in Channel B bit space (outside FeatureBits::AllCore).
namespace CanvasFlipModule {
inline constexpr std::uint32_t Feature = 512;

enum class PivotMode : int {
    SmartCenter  = 0, // Canvas center when visible, else viewport center
    BrushCursor  = 1, // Anchor flip around current brush/cursor position when over canvas
    WindowCenter = 2, // Native CSP viewport/window-center flip (bypass custom pivot)
};

inline constexpr std::uint32_t kDefaultHoldIntervalMs = 300;
inline constexpr std::uint32_t kMaxHoldIntervalMs = 1000;

struct Settings {
    bool enabled = true;
    PivotMode pivotMode = PivotMode::SmartCenter;
    std::uint32_t holdIntervalMs = kDefaultHoldIntervalMs;
};

void Prepare(const wchar_t* ini, bool supported) noexcept;
bool InitializeHooks(void* base) noexcept;
bool InitializeHooks(void* base, const CspProfileV2::CanvasFlipBinding* binding) noexcept;
bool Available() noexcept;
bool Requested() noexcept;
bool Active() noexcept;
Settings GetSettings() noexcept;
PivotMode GetPivotMode() noexcept;
std::uint32_t GetHoldIntervalMs() noexcept;
bool SetEnabled(bool enabled) noexcept;
bool SetPivotMode(PivotMode mode) noexcept;
bool SetHoldIntervalMs(std::uint32_t intervalMs) noexcept;
void CommitPreference(bool enabled) noexcept;
void CommitPivotMode(PivotMode mode) noexcept;
void CommitHoldIntervalMs(std::uint32_t intervalMs) noexcept;
// Notification from Edit -> Rotate/Flip Canvas (mode 0..4) so brush-centered
// flip also keeps the painted feature under the brush tip across CSP 5.1.5's
// deferred WholeCanvasTransformed dispatch.
void BeginEditRotateFlip(int mode) noexcept;
void EndEditRotateFlip(bool succeeded) noexcept;
void CancelPendingEditRotateFlip() noexcept;
// Rate-limits long-press keyboard-shortcut flips to once per second when
// Smart Flip is enabled; returns true if the flip should proceed.
bool AllowShortcutFlip() noexcept;

struct CanvasTransformInfo {
    bool         valid               = false;
    bool         hasTrackedViews     = false;
    double       screenPxPerCanvasPx = 1.0;
    double       viewDpiScale        = 1.0;
    double       canvasDpi           = 72.0;
    double       axisXX              = 1.0;
    double       axisXY              = 0.0;
    double       axisYX              = 0.0;
    double       axisYY              = 1.0;
    double       rotateDeg           = 0.0;
    bool         flipH               = false;
    bool         flipV               = false;
    std::int32_t viewportLeft        = 0;
    std::int32_t viewportTop         = 0;
    std::int32_t viewportRight       = 0;
    std::int32_t viewportBottom      = 0;
};

// UI-thread read-only query of the active document canvas transform under a physical screen point.
bool QueryCanvasTransformAtScreenPoint(std::int32_t screenX, std::int32_t screenY, CanvasTransformInfo& out) noexcept;
// UI-thread read-only conversion from a PWView local coordinate to exact physical screen pixel
// (plus optional live canvas scale/DPI/basis snapshot for that PWView).
bool ConvertViewLocalPointToScreen(
    void* pwViewObj,
    double localX,
    double localY,
    std::int32_t& outScreenX,
    std::int32_t& outScreenY,
    CanvasTransformInfo* outXform = nullptr) noexcept;
// UI-thread acquisition of a retained shared_ptr<PWView> + host HWND under a physical screen point.
// Caller owns outViewSp (must either pass it to a consuming native function or release its refcount).
bool AcquireCanvasViewAtScreenPoint(
    std::int32_t screenX,
    std::int32_t screenY,
    NativeShared& outViewSp,
    void*& outHostHwnd) noexcept;
void Shutdown() noexcept;
}
