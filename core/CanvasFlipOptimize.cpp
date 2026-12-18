#define NOMINMAX
#include "CanvasFlipModule.h"
#include "CanvasFlipMath.h"
#include "CspPlus.h"
#include "NativeBridge.h"
#include "NavigatorPreviewModule.h"
#include "ChannelBBindings.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <mutex>

namespace {

// CSP 5.1.5.0 RVAs (verified against SHA-256 6a80a8ff...):
// Hook targets (10):
constexpr uintptr_t RVA_SET_REVERSE_HORZ = 0x2aaf400;
constexpr uintptr_t RVA_SET_REVERSE_VERT = 0x2aaf620;
constexpr uintptr_t RVA_GET_VIEWPORT_CENTER_CANVAS = 0x2a9f370;
constexpr uintptr_t RVA_ON_WHOLE_CANVAS_TRANSFORMED = 0x2aadcb0;
constexpr uintptr_t RVA_APPLY_VIEW_INFO = 0x2aa88a0;
constexpr uintptr_t RVA_PRE_TRANSLATE_KEY_MSG = 0x1b1f9a0;
constexpr uintptr_t RVA_CANVAS_VIEW_SET_TRANSFORM = 0x24723f0;
constexpr uintptr_t RVA_CANVAS_VIEW_DTOR = 0x246c8d0;
constexpr uintptr_t RVA_MIPMAP_INVALIDATE_RECT = 0x255efe0;
constexpr uintptr_t RVA_CACHE_ENSURE_RECT = 0x26501f0;

// Auxiliary helper RVAs (guard-verified >= 12 bytes, never hooked):
constexpr uintptr_t RVA_PWVIEW_GET_RECT = 0x19c7500;
constexpr uintptr_t RVA_GET_CANVAS_OBJ = 0x2a9f480;
constexpr uintptr_t RVA_GET_CANVAS_WIDTH = 0x228ead0;
constexpr uintptr_t RVA_GET_CANVAS_HEIGHT = 0x228e6b0;
constexpr uintptr_t RVA_CANVAS_POS_TO_WINDOW_POS = 0x2a9ba70;
constexpr uintptr_t RVA_DOC_GET_VIEW_CONTAINER = 0x1a2a180;
constexpr uintptr_t RVA_VIEW_LOOKUP_BY_PROP = 0x2a98d10;
constexpr uintptr_t RVA_VIEW_GET_CANVAS_VIEW = 0x2aa0ce0;
constexpr uintptr_t RVA_GET_PROP_ID = 0x19e58f0;
constexpr uintptr_t RVA_SET_INT_PROP = 0xaa3a30;
constexpr uintptr_t RVA_PWVIEW_TO_SHARED = 0x19cd400;
constexpr uintptr_t RVA_SET_SCROLL_OFFSET = 0x2472c40;
constexpr uintptr_t RVA_WINDOW_POS_TO_CANVAS_POS = 0x2ab5bc0;
constexpr uintptr_t RVA_VIEW_CONVERT_RECT_TO_SCREEN = 0x19d07a0;
constexpr uintptr_t RVA_VIEW_CONVERT_PT_FROM_SCREEN = 0x19cda30;
constexpr uintptr_t RVA_VIEW_GET_WINDOW = 0x19cd130;
constexpr uintptr_t RVA_VIEW_GET_DPI_SCALE = 0x19ca500;

// CSP 5.1.5.0 property descriptor globals:
constexpr uintptr_t RVA_PROP_MAIN_VIEW = 0x55d3ce0;
constexpr uintptr_t RVA_PROP_SEC_VIEW = 0x55d3d08;
constexpr uintptr_t RVA_PROP_RESET_SCROLL = 0x55d3768;

constexpr size_t OFFSET_CANVAS_VIEW_MIPMAP_28 = 0x28;
constexpr size_t OFFSET_CANVAS_VIEW_MIPMAP_38 = 0x38;
constexpr size_t OFFSET_CANVAS_VIEW_SCROLL = 0xf8;
constexpr size_t OFFSET_CANVAS_VIEW_DISPLAY_OPT = 0x108;
constexpr size_t SIZE_CANVAS_VIEW_DISPLAY_OPT = 0x28;
constexpr size_t OFFSET_CANVAS_VIEW_PRIMARY_CACHE = 0x1348;
constexpr size_t OFFSET_CANVAS_VIEW_SECONDARY_CACHE = 0x1358;
constexpr size_t OFFSET_CANVAS_VIEW_FORMAT_B = 0x1368;
constexpr size_t OFFSET_CANVAS_VIEW_FORMAT_A = 0x136c;

constexpr size_t OFFSET_CACHE_TOTAL_WIDTH = 0x08;
constexpr size_t OFFSET_CACHE_TOTAL_HEIGHT = 0x0c;
constexpr size_t OFFSET_CACHE_SURFACE = 0x10;
constexpr size_t OFFSET_CACHE_VALID_RECT = 0x20;

// Clean instruction-boundary prologues for the 10 hooks (no RIP-relative insns):
constexpr unsigned char GUARD_SET_REVERSE_HORZ[14] = {
    0x48, 0x89, 0x5c, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x55, 0x57, 0x41, 0x56
};
constexpr unsigned char GUARD_SET_REVERSE_VERT[14] = {
    0x48, 0x89, 0x5c, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x55, 0x57, 0x41, 0x56
};
constexpr unsigned char GUARD_GET_VIEWPORT_CENTER_CANVAS[18] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57,
    0x48, 0x81, 0xec, 0x80, 0x00, 0x00, 0x00
};
constexpr unsigned char GUARD_ON_WHOLE_CANVAS_TRANSFORMED[15] = {
    0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x18, 0x48, 0x89, 0x70, 0x20, 0x48, 0x89, 0x48, 0x08
};
constexpr unsigned char GUARD_APPLY_VIEW_INFO[12] = {
    0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x10, 0x48, 0x89, 0x70, 0x18, 0x55
};
constexpr unsigned char GUARD_PRE_TRANSLATE_KEY_MSG[15] = {
    0x40, 0x55, 0x57, 0x48, 0x8d, 0x6c, 0x24, 0xb1, 0x48, 0x81, 0xec, 0xc8, 0x00, 0x00, 0x00
};
constexpr unsigned char GUARD_CANVAS_VIEW_SET_TRANSFORM[15] = {
    0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48, 0x89, 0x7c, 0x24, 0x20
};
constexpr unsigned char GUARD_CANVAS_VIEW_DTOR[15] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18
};
constexpr unsigned char GUARD_MIPMAP_INVALIDATE_RECT[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x10, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57
};
constexpr unsigned char GUARD_CACHE_ENSURE_RECT[12] = {
    0x48, 0x89, 0x5c, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x55, 0x57
};

// Auxiliary function byte guards:
constexpr unsigned char GUARD_PWVIEW_GET_RECT[12] = {
    0x40, 0x53, 0x48, 0x83, 0xec, 0x50, 0x48, 0x8b, 0x05, 0x1b, 0x3e, 0x80
};
constexpr unsigned char GUARD_GET_CANVAS_OBJ[12] = {
    0x4c, 0x8b, 0xdc, 0x49, 0x89, 0x5b, 0x08, 0x49, 0x89, 0x73, 0x20, 0x49
};
constexpr unsigned char GUARD_GET_CANVAS_WIDTH[12] = {
    0x48, 0x83, 0xec, 0x38, 0x0f, 0x10, 0x81, 0xc8, 0x00, 0x00, 0x00, 0x33
};
constexpr unsigned char GUARD_GET_CANVAS_HEIGHT[12] = {
    0x48, 0x83, 0xec, 0x38, 0x0f, 0x10, 0x81, 0xd8, 0x00, 0x00, 0x00, 0x33
};
constexpr unsigned char GUARD_CANVAS_POS_TO_WINDOW_POS[12] = {
    0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x08, 0x48, 0x89, 0x70, 0x20, 0x55
};
constexpr unsigned char GUARD_DOC_GET_VIEW_CONTAINER[12] = {
    0x48, 0x89, 0x54, 0x24, 0x10, 0x48, 0x89, 0x4c, 0x24, 0x08, 0x53, 0x56
};
constexpr unsigned char GUARD_VIEW_LOOKUP_BY_PROP[15] = {
    0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48, 0x89, 0x4c, 0x24, 0x08
};
constexpr unsigned char GUARD_VIEW_GET_CANVAS_VIEW[12] = {
    0x4c, 0x8b, 0xdc, 0x49, 0x89, 0x53, 0x10, 0x49, 0x89, 0x4b, 0x08, 0x53
};
constexpr unsigned char GUARD_GET_PROP_ID[14] = {
    0x40, 0x53, 0x48, 0x83, 0xec, 0x30, 0x48, 0x8b, 0xd9, 0x48, 0x89, 0x4c, 0x24, 0x28
};
constexpr unsigned char GUARD_SET_INT_PROP[15] = {
    0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48, 0x89, 0x4c, 0x24, 0x08
};
constexpr unsigned char GUARD_PWVIEW_TO_SHARED[13] = {
    0x45, 0x33, 0xd2, 0x4c, 0x8b, 0xc9, 0x4c, 0x89, 0x12, 0x4c, 0x8b, 0x41, 0x20
};
constexpr unsigned char GUARD_SET_SCROLL_OFFSET[12] = {
    0x48, 0x89, 0x91, 0xf8, 0x00, 0x00, 0x00, 0xc3, 0xcc, 0xcc, 0xcc, 0xcc
};
constexpr unsigned char GUARD_WINDOW_POS_TO_CANVAS_POS[15] = {
    0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x08, 0x48, 0x89, 0x70, 0x20, 0x55, 0x57, 0x41, 0x56
};
constexpr unsigned char GUARD_VIEW_CONVERT_RECT_TO_SCREEN[16] = {
    0x40, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8d, 0x6c, 0x24, 0xd9
};
constexpr unsigned char GUARD_VIEW_CONVERT_PT_FROM_SCREEN[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x55, 0x57, 0x41, 0x54, 0x41, 0x56
};
constexpr unsigned char GUARD_VIEW_GET_WINDOW[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x20, 0x56, 0x57, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xec
};
constexpr unsigned char GUARD_VIEW_GET_DPI_SCALE[15] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x50, 0x0f, 0x29, 0x74, 0x24, 0x40
};

using SetReverseFn = void(*)(NativeShared*, int);
using GetViewportCenterFn = CanvasFlip::Point2d*(*)(CanvasFlip::Point2d*, NativeShared*);
using OnWholeCanvasTransformedFn = void(*)(NativeShared*);
using ApplyViewInfoFn = void(*)(void*);
using PreTranslateKeyMsgFn = int(*)(const MSG*);
using CanvasViewSetTransformFn = void(*)(void*, double, double, int, int);
using CanvasViewDtorFn = void(*)(void*);
using MipmapInvalidateRectFn = void(*)(void*, const void*, int);
using CacheEnsureRectFn = void(*)(void*, const void*, int, int);

using PwViewGetRectFn = CanvasFlip::RectI*(*)(void*, CanvasFlip::RectI*);
using GetCanvasObjFn = NativeShared*(*)(NativeShared*, NativeShared*);
using GetCanvasDimFn = int(*)(void*);
using CanvasToWindowFn = CanvasFlip::Point2d*(*)(CanvasFlip::Point2d*, NativeShared*, const CanvasFlip::Point2d*);
using DocGetViewContainerFn = NativeShared*(*)(NativeShared*, NativeShared*);
using ViewLookupByPropFn = int(*)(NativeShared*, int, NativeShared*);
using ViewGetCanvasViewFn = NativeShared*(*)(NativeShared*, NativeShared*);
using GetPropIdFn = int(*)(void*);
using SetIntPropFn = void(*)(NativeShared*, int, int);
using PwViewToSharedFn = NativeShared*(*)(void*, NativeShared*);
using SetScrollOffsetFn = void(*)(void*, uint64_t);
using WindowToCanvasFn = CanvasFlip::Point2d*(*)(CanvasFlip::Point2d*, NativeShared*, const CanvasFlip::Point2d*);
using ViewConvertRectToScreenFn = int(*)(void*, CanvasFlip::RectI*, const CanvasFlip::RectI*);
using ViewConvertPtFromScreenFn = int(*)(void*, int32_t*, const int32_t*);
using ViewGetWindowFn = NativeShared*(*)(void*, NativeShared*);
using ViewGetDpiScaleFn = double(*)(void*);

unsigned char* g_hostBase = nullptr;
CspProfileV2::CanvasFlipBinding g_binding{};
SetReverseFn g_origSetReverseHorz = nullptr;
SetReverseFn g_origSetReverseVert = nullptr;
GetViewportCenterFn g_origGetViewportCenter = nullptr;
OnWholeCanvasTransformedFn g_origOnWholeCanvasTransformed = nullptr;
ApplyViewInfoFn g_origApplyViewInfo = nullptr;
PreTranslateKeyMsgFn g_origPreTranslateKeyMsg = nullptr;
CanvasViewSetTransformFn g_origCanvasViewSetTransform = nullptr;
CanvasViewDtorFn g_origCanvasViewDtor = nullptr;
MipmapInvalidateRectFn g_origMipmapInvalidateRect = nullptr;
CacheEnsureRectFn g_origCacheEnsureRect = nullptr;

std::atomic<bool> g_supportedHost{false};
std::atomic<bool> g_hooksInstalled{false};
std::atomic<bool> g_requested{true};
std::atomic<bool> g_enabled{true};
std::atomic<int> g_requestedPivotMode{static_cast<int>(CanvasFlipModule::PivotMode::SmartCenter)};
std::atomic<int> g_pivotMode{static_cast<int>(CanvasFlipModule::PivotMode::SmartCenter)};
std::atomic<uint32_t> g_requestedHoldIntervalMs{CanvasFlipModule::kDefaultHoldIntervalMs};
std::atomic<uint32_t> g_holdIntervalMs{CanvasFlipModule::kDefaultHoldIntervalMs};
std::atomic<DWORD> g_uiThreadId{0};
std::atomic<size_t> g_surfaceCacheOccupied{0};
std::atomic<size_t> g_surfaceCacheCleanCount{0};
std::atomic<int> g_pendingViewFlipAxis{static_cast<int>(CanvasFlip::Axis::None)};
std::atomic<uint64_t> g_pendingViewFlipMs{0};

struct ViewFlipContext {
    CanvasFlip::Axis axis = CanvasFlip::Axis::None;
    uintptr_t inPlaceViewKey = 0;
    uint64_t inPlaceSavedOffset = 0;
    bool preserveScroll = false;
    bool pinToTarget = false;
    CanvasFlip::Point2d pinCanvasPt{};
    CanvasFlip::Point2d pinTargetWin{};
    double pinDpiScale = 1.0;
};

struct KeyShortcutScopeState {
    bool active = false;
    bool isRepeat = false;
    uint32_t keyCode = 0;
    uint32_t modifiers = 0;
    int decision = 0; // 0 = undecided, 1 = allowed for this keydown, -1 = suppressed for this keydown
};

thread_local ViewFlipContext g_viewFlipCtx{};
thread_local CanvasFlip::WholeCanvasSnapshot g_wholeCanvasCtx{};
thread_local KeyShortcutScopeState g_keyScope{};
thread_local bool g_inApplyViewInfo = false;
thread_local void* g_applyPwViewObj = nullptr;

struct ApplyViewInfoScope {
    bool prev;
    void* prevView;
    explicit ApplyViewInfoScope(void* pwViewObj) noexcept
        : prev(g_inApplyViewInfo), prevView(g_applyPwViewObj) {
        g_inApplyViewInfo = true;
        g_applyPwViewObj = pwViewObj;
    }
    ~ApplyViewInfoScope() noexcept {
        g_inApplyViewInfo = prev;
        g_applyPwViewObj = prevView;
    }
};

struct TrackedCanvasViewEntry {
    void*    pwViewObj  = nullptr;
    void*    canvasView = nullptr;
    double   scale      = 1.0;
    double   rotateDeg  = 0.0;
    int      flipH      = 0;
    int      flipV      = 0;
    uint64_t stamp      = 0;
    bool     occupied   = false;
};

constexpr size_t kMaxTrackedCanvasViews = 16;
std::mutex g_trackedViewsMutex;
TrackedCanvasViewEntry g_trackedViews[kMaxTrackedCanvasViews]{};
uint64_t g_trackedViewStamp = 0;

void RecordTrackedCanvasView(void* pwViewObj, void* canvasView, double scale, double rotateDeg, int flipH, int flipV) noexcept {
    if (!pwViewObj || !canvasView) return;
    std::lock_guard<std::mutex> lock(g_trackedViewsMutex);
    const uint64_t stamp = ++g_trackedViewStamp;
    TrackedCanvasViewEntry* slot = nullptr;
    TrackedCanvasViewEntry* oldest = &g_trackedViews[0];
    for (auto& e : g_trackedViews) {
        if (e.occupied && (e.canvasView == canvasView || e.pwViewObj == pwViewObj)) {
            slot = &e;
            break;
        }
        if (!e.occupied) {
            if (!slot) slot = &e;
        } else if (oldest->occupied && e.stamp < oldest->stamp) {
            oldest = &e;
        }
    }
    if (!slot) slot = oldest;
    slot->pwViewObj  = pwViewObj;
    slot->canvasView = canvasView;
    slot->scale      = scale;
    slot->rotateDeg  = rotateDeg;
    slot->flipH      = flipH;
    slot->flipV      = flipV;
    slot->stamp      = stamp;
    slot->occupied   = true;
}

void TouchTrackedPwView(void* pwViewObj) noexcept {
    if (!pwViewObj) return;
    std::lock_guard<std::mutex> lock(g_trackedViewsMutex);
    for (auto& e : g_trackedViews) {
        if (e.occupied && e.pwViewObj == pwViewObj) {
            e.stamp = ++g_trackedViewStamp;
            break;
        }
    }
}

void EvictTrackedCanvasView(void* canvasView) noexcept {
    if (!canvasView) return;
    std::lock_guard<std::mutex> lock(g_trackedViewsMutex);
    for (auto& e : g_trackedViews) {
        if (e.occupied && e.canvasView == canvasView) {
            e = TrackedCanvasViewEntry{};
        }
    }
}

void ClearTrackedCanvasViews() noexcept {
    std::lock_guard<std::mutex> lock(g_trackedViewsMutex);
    for (auto& e : g_trackedViews) {
        e = TrackedCanvasViewEntry{};
    }
}

std::mutex g_editFlipMutex;
CanvasFlip::PendingEditFlipTracker g_pendingEditFlip{};

std::mutex g_postApplyMutex;
CanvasFlip::PendingViewFlipPostApply g_pendingPostApply{};

struct KeyShortcutScopeGuard {
    KeyShortcutScopeState prev;
    KeyShortcutScopeGuard(uint32_t keyCode, uint32_t modifiers, bool isRepeat) noexcept : prev(g_keyScope) {
        g_keyScope = KeyShortcutScopeState{true, isRepeat, keyCode, modifiers, 0};
    }
    ~KeyShortcutScopeGuard() noexcept {
        g_keyScope = prev;
    }
};

std::mutex g_holdMutex;
CanvasFlip::ShortcutHoldThrottle g_holdThrottle{};

struct ViewFlipScope {
    ViewFlipContext prev;
    explicit ViewFlipScope(CanvasFlip::Axis axis) noexcept : prev(g_viewFlipCtx) {
        g_viewFlipCtx = ViewFlipContext{};
        g_viewFlipCtx.axis = axis;
    }
    ~ViewFlipScope() noexcept {
        g_viewFlipCtx = prev;
    }
};

struct WholeCanvasFlipScope {
    CanvasFlip::WholeCanvasSnapshot prev;
    explicit WholeCanvasFlipScope(const CanvasFlip::WholeCanvasSnapshot& snap) noexcept
        : prev(g_wholeCanvasCtx)
    {
        g_wholeCanvasCtx = snap;
    }
    ~WholeCanvasFlipScope() noexcept {
        g_wholeCanvasCtx = prev;
    }
};

std::mutex g_cacheMutex;
CanvasFlip::FlipCacheEntry g_cache[8]{};
uint64_t g_cacheTick = 0;

std::mutex g_surfaceCacheMutex;
CanvasFlip::FlipSurfaceCache<NativeShared> g_surfaceCache{};
std::atomic<uint64_t> g_asyncSuppressedCount{0};
std::atomic<uint64_t> g_keyCallbackSuppressedCount{0};
std::atomic<uint64_t> g_keyDownEvents{0};
std::atomic<uint64_t> g_setRevHorzCalls{0};
std::atomic<uint64_t> g_setRevVertCalls{0};
std::atomic<uint64_t> g_wholeCanvasCalls{0};
std::atomic<uint64_t> g_applySetTransformCalls{0};
std::atomic<uint64_t> g_otherSetTransformCalls{0};

inline uint64_t DoubleBits(double v) noexcept {
    uint64_t bits = 0;
    static_assert(sizeof(bits) == sizeof(v));
    // Normalize -0.0 to +0.0 so bit comparison is exact.
    if (v == 0.0) v = 0.0;
    memcpy(&bits, &v, sizeof(bits));
    return bits;
}

inline uintptr_t ExtractNativeSharedObj(const NativeShared& sp) noexcept {
    return reinterpret_cast<uintptr_t>(sp.object);
}

void ReleaseNativeShared(NativeShared& sp) noexcept {
    void* ctrl = sp.control;
    sp.object = nullptr;
    sp.control = nullptr;
    if (!ctrl) return;
    auto* uses = reinterpret_cast<volatile LONG*>(static_cast<unsigned char*>(ctrl) + 8);
    if (InterlockedDecrement(uses) == 0) {
        auto** vtbl = *reinterpret_cast<void(***)(void*)>(ctrl);
        if (vtbl && vtbl[1]) vtbl[1](ctrl);
        auto* weaks = reinterpret_cast<volatile LONG*>(static_cast<unsigned char*>(ctrl) + 12);
        if (InterlockedDecrement(weaks) == 0) {
            if (vtbl && vtbl[2]) vtbl[2](ctrl);
        }
    }
}

struct ProbedViewGeometry {
    bool ok = false;
    bool hasScroll = false;
    bool hasCursor = false;
    uintptr_t viewKey = 0;
    uint64_t packedScrollOffset = 0;
    CanvasFlip::RectI viewport{};
    double canvasW = 0.0;
    double canvasH = 0.0;
    double dpiScale = 1.0;
    CanvasFlip::Point2d p00Win{};
    CanvasFlip::Point2d pW0Win{};
    CanvasFlip::Point2d p0HWin{};
    CanvasFlip::Point2d cursorLocalWin{};
    CanvasFlip::Point2d cursorCanvasPt{};
    const char* cursorFailReason = nullptr;
};

bool ReadPtrSafe(uintptr_t addr, void* dst, size_t size) noexcept {
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(addr), dst, size, &got) != FALSE && got == size;
}

bool ProbeCursorAtScreenPointSeh(
    unsigned char* base,
    const NativeShared* viewSp,
    const CanvasFlip::RectI& localRect,
    POINT cursorScreen,
    CanvasFlip::Point2d* outLocalWin,
    CanvasFlip::Point2d* outCanvasPt,
    double* outDpiScale,
    const char** outFailReason) noexcept
{
    auto setReason = [&](const char* r) noexcept {
        if (outFailReason) *outFailReason = r;
    };
    setReason(nullptr);
    if (!base || !viewSp || !viewSp->object || !outLocalWin || !outCanvasPt || !outDpiScale) {
        setReason("bad-args");
        return false;
    }

    bool ok = false;
    NativeShared rootViewSp{nullptr, nullptr};
    __try {
        auto convertRectToScreen = reinterpret_cast<ViewConvertRectToScreenFn>(base + g_binding.rvaViewConvertRectToScreen);
        auto convertPtFromScreen = reinterpret_cast<ViewConvertPtFromScreenFn>(base + g_binding.rvaViewConvertPtFromScreen);
        auto getWindow = reinterpret_cast<ViewGetWindowFn>(base + g_binding.rvaViewGetWindow);
        auto getDpiScale = reinterpret_cast<ViewGetDpiScaleFn>(base + g_binding.rvaViewGetDpiScale);
        auto winToCanvas = reinterpret_cast<WindowToCanvasFn>(base + g_binding.rvaWindowPosToCanvasPos);

        CanvasFlip::Point2d localPt{};
        bool mapped = false;
        CanvasFlip::RectI screenRect{};
        if (convertRectToScreen(viewSp->object, &screenRect, &localRect) &&
            screenRect.right > screenRect.left &&
            screenRect.bottom > screenRect.top) {
            mapped = CanvasFlip::MapScreenCursorToViewLocal(
                localRect, screenRect, cursorScreen.x, cursorScreen.y, localPt);
            if (!mapped) {
                setReason("outside-view-rect");
                return false;
            }
        } else {
            // Fallback to native PWView::ConvertPointFromScreen (0x19cda30) if rect conversion returned 0.
            const int32_t inScreen[2] = {cursorScreen.x, cursorScreen.y};
            int32_t outLocalI[2] = {0, 0};
            if (!convertPtFromScreen(viewSp->object, outLocalI, inScreen)) {
                setReason("convert-failed");
                return false;
            }
            if (outLocalI[0] < localRect.left || outLocalI[0] >= localRect.right ||
                outLocalI[1] < localRect.top || outLocalI[1] >= localRect.bottom) {
                setReason("outside-local-rect");
                return false;
            }
            localPt.x = static_cast<double>(outLocalI[0]) + 0.5;
            localPt.y = static_cast<double>(outLocalI[1]) + 0.5;
            mapped = true;
        }
        if (!mapped) {
            setReason("map-failed");
            return false;
        }

        // Reject cursor if occluded by a non-click-through floating palette or another top-level window.
        // CSP 5.1.5 verified chain (PWSash::ConvertRectToScreen @ 0x1b56670 -> PWWindow @ 0x1a12530):
        //   ViewGetWindow(0x19cd130) -> PWSash* (root PWView)
        //   PWSash + 0x240/+0x248    -> weak_ptr<PWWindow>
        //   PWWindow + 0x20          -> PWOSWindow*
        //   PWOSWindow + 0xd0        -> HWND
        getWindow(viewSp->object, &rootViewSp);
        if (rootViewSp.object) {
            void* pwWinObj = nullptr;
            void* pwWinCtrl = nullptr;
            LONG pwWinUses = 0;
            void* osWin = nullptr;
            HWND hostHwnd = nullptr;
            if (ReadPtrSafe(reinterpret_cast<uintptr_t>(rootViewSp.object) + 0x240, &pwWinObj, sizeof(pwWinObj)) && pwWinObj &&
                ReadPtrSafe(reinterpret_cast<uintptr_t>(rootViewSp.object) + 0x248, &pwWinCtrl, sizeof(pwWinCtrl)) && pwWinCtrl &&
                ReadPtrSafe(reinterpret_cast<uintptr_t>(pwWinCtrl) + 8, &pwWinUses, sizeof(pwWinUses)) && pwWinUses > 0 &&
                ReadPtrSafe(reinterpret_cast<uintptr_t>(pwWinObj) + g_binding.offPwWindowOsWin, &osWin, sizeof(osWin)) && osWin &&
                ReadPtrSafe(reinterpret_cast<uintptr_t>(osWin) + g_binding.offPwOsWindowHwnd, &hostHwnd, sizeof(hostHwnd)) && hostHwnd &&
                IsWindow(hostHwnd)) {
                HWND under = WindowFromPoint(cursorScreen);
                if (under) {
                    HWND underRoot = GetAncestor(under, GA_ROOT);
                    HWND hostRoot = GetAncestor(hostHwnd, GA_ROOT);
                    if (underRoot && hostRoot && underRoot != hostRoot) {
                        const LONG_PTR exStyle = GetWindowLongPtrW(underRoot, GWL_EXSTYLE);
                        if ((exStyle & WS_EX_TRANSPARENT) == 0) {
                            ReleaseNativeShared(rootViewSp);
                            setReason("occluded-window");
                            return false;
                        }
                    }
                }
            }
        }
        ReleaseNativeShared(rootViewSp);

        double dpi = getDpiScale(viewSp->object);
        if (!std::isfinite(dpi) || !(dpi > 0.0)) dpi = 1.0;

        CanvasFlip::Point2d canvasPt{};
        NativeShared viewCopy = RetainNative(*viewSp);
        winToCanvas(&canvasPt, &viewCopy, &localPt);
        if (!CanvasFlip::IsFinitePoint(canvasPt)) {
            setReason("non-finite-canvas-pt");
            return false;
        }

        *outLocalWin = localPt;
        *outCanvasPt = canvasPt;
        *outDpiScale = dpi;
        ok = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReleaseNativeShared(rootViewSp);
        setReason("seh-exception");
        ok = false;
    }
    return ok;
}

bool ProbeCursorInViewSeh(
    unsigned char* base,
    const NativeShared* viewSp,
    const CanvasFlip::RectI& localRect,
    CanvasFlip::Point2d* outLocalWin,
    CanvasFlip::Point2d* outCanvasPt,
    double* outDpiScale,
    const char** outFailReason) noexcept
{
    POINT cursorScreen{};
    if (!GetCursorPos(&cursorScreen)) {
        if (outFailReason) *outFailReason = "get-cursor-pos-failed";
        return false;
    }
    return ProbeCursorAtScreenPointSeh(
        base, viewSp, localRect, cursorScreen, outLocalWin, outCanvasPt, outDpiScale, outFailReason);
}

bool AdjustRawViewScrollToPinSeh(
    unsigned char* base,
    void* pwViewObj,
    const CanvasFlip::Point2d& targetCanvasPt,
    const CanvasFlip::Point2d& targetWinPt,
    double dpiScale) noexcept
{
    if (!base || !pwViewObj || !CanvasFlip::IsFinitePoint(targetCanvasPt) || !CanvasFlip::IsFinitePoint(targetWinPt)) {
        return false;
    }
    bool adjusted = false;
    NativeShared viewSp{nullptr, nullptr};
    NativeShared canvasViewSp{nullptr, nullptr};
    __try {
        auto toShared = reinterpret_cast<PwViewToSharedFn>(base + g_binding.rvaPwViewToShared);
        auto canvasToWin = reinterpret_cast<CanvasToWindowFn>(base + g_binding.rvaCanvasPosToWindowPos);
        auto getCanvasView = reinterpret_cast<ViewGetCanvasViewFn>(base + g_binding.rvaViewGetCanvasView);
        auto setScrollOffset = reinterpret_cast<SetScrollOffsetFn>(base + g_binding.rvaSetScrollOffset);
        auto getDpiScale = reinterpret_cast<ViewGetDpiScaleFn>(base + g_binding.rvaViewGetDpiScale);

        toShared(pwViewObj, &viewSp);
        if (!viewSp.object) {
            ReleaseNativeShared(viewSp);
            return false;
        }
        double dpi = dpiScale;
        if (!std::isfinite(dpi) || !(dpi > 0.0)) {
            dpi = getDpiScale(viewSp.object);
            if (!std::isfinite(dpi) || !(dpi > 0.0)) dpi = 1.0;
        }

        CanvasFlip::Point2d actualWin{};
        NativeShared viewForPos = RetainNative(viewSp);
        canvasToWin(&actualWin, &viewForPos, &targetCanvasPt);

        NativeShared viewForScroll = RetainNative(viewSp);
        getCanvasView(&canvasViewSp, &viewForScroll);
        if (canvasViewSp.object && CanvasFlip::IsFinitePoint(actualWin)) {
            const uint64_t curPacked = *reinterpret_cast<const uint64_t*>(
                static_cast<const unsigned char*>(canvasViewSp.object) + g_binding.offCanvasViewScroll);
            const auto curOff = CanvasFlip::UnpackScrollOffset(curPacked);
            const auto nextOff = CanvasFlip::ComputeScrollAdjustment(curOff, actualWin, targetWinPt, dpi);
            if (nextOff.x != curOff.x || nextOff.y != curOff.y) {
                setScrollOffset(canvasViewSp.object, CanvasFlip::PackScrollOffset(nextOff.x, nextOff.y));
                adjusted = true;
            }
        }
        ReleaseNativeShared(canvasViewSp);
        ReleaseNativeShared(viewSp);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReleaseNativeShared(canvasViewSp);
        ReleaseNativeShared(viewSp);
        adjusted = false;
    }
    return adjusted;
}

// Plain SEH-safe helpers (no C++ objects with non-trivial destructors in these frames).
void ProbeViewGeometrySeh(
    unsigned char* base,
    const NativeShared* viewSp,
    ProbedViewGeometry* out) noexcept
{
    out->ok = false;
    out->hasScroll = false;
    if (!base || !viewSp || !viewSp->object) return;

    NativeShared canvasSp{nullptr, nullptr};
    NativeShared canvasViewSp{nullptr, nullptr};
    __try {
        auto getRect = reinterpret_cast<PwViewGetRectFn>(base + g_binding.rvaPwViewGetRect);
        auto getCanvas = reinterpret_cast<GetCanvasObjFn>(base + g_binding.rvaGetCanvasObj);
        auto getWidth = reinterpret_cast<GetCanvasDimFn>(base + g_binding.rvaGetCanvasWidth);
        auto getHeight = reinterpret_cast<GetCanvasDimFn>(base + g_binding.rvaGetCanvasHeight);
        auto canvasToWin = reinterpret_cast<CanvasToWindowFn>(base + g_binding.rvaCanvasPosToWindowPos);
        auto getCanvasView = reinterpret_cast<ViewGetCanvasViewFn>(base + g_binding.rvaViewGetCanvasView);

        CanvasFlip::RectI rc{};
        getRect(viewSp->object, &rc);
        if (rc.right <= rc.left || rc.bottom <= rc.top) return;

        // Snapshot current scrollOffset so in-place view flip can preserve it cleanly
        // (immune to DPI rounding drift and any stale ViewInfo + 0x40 centering flag).
        NativeShared viewForScroll = RetainNative(*viewSp);
        getCanvasView(&canvasViewSp, &viewForScroll);
        if (canvasViewSp.object) {
            out->packedScrollOffset = *reinterpret_cast<const uint64_t*>(
                static_cast<const unsigned char*>(canvasViewSp.object) + g_binding.offCanvasViewScroll);
            out->hasScroll = true;
        }
        ReleaseNativeShared(canvasViewSp);

        // GetCanvasObj consumes a passed-by-value shared_ptr<PWView>.
        NativeShared viewCopy = RetainNative(*viewSp);
        getCanvas(&canvasSp, &viewCopy);
        if (!canvasSp.object) {
            ReleaseNativeShared(canvasSp);
            return;
        }
        const int w = getWidth(canvasSp.object);
        const int h = getHeight(canvasSp.object);
        ReleaseNativeShared(canvasSp);
        if (w <= 0 || h <= 0) return;

        const CanvasFlip::Point2d c00{0.0, 0.0};
        const CanvasFlip::Point2d cW0{static_cast<double>(w), 0.0};
        const CanvasFlip::Point2d c0H{0.0, static_cast<double>(h)};
        CanvasFlip::Point2d w00{}, wW0{}, w0H{};

        // CanvasPosToWindowPos consumes a passed-by-value shared_ptr<PWView>.
        NativeShared v1 = RetainNative(*viewSp);
        canvasToWin(&w00, &v1, &c00);
        NativeShared v2 = RetainNative(*viewSp);
        canvasToWin(&wW0, &v2, &cW0);
        NativeShared v3 = RetainNative(*viewSp);
        canvasToWin(&w0H, &v3, &c0H);

        out->viewKey = reinterpret_cast<uintptr_t>(viewSp->object);
        out->viewport = rc;
        out->canvasW = static_cast<double>(w);
        out->canvasH = static_cast<double>(h);
        out->p00Win = w00;
        out->pW0Win = wW0;
        out->p0HWin = w0H;
        out->ok = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out->ok = false;
        out->hasScroll = false;
    }
    if (out->ok &&
        g_pivotMode.load(std::memory_order_acquire) == static_cast<int>(CanvasFlipModule::PivotMode::BrushCursor)) {
        out->hasCursor = ProbeCursorInViewSeh(
            base, viewSp, out->viewport, &out->cursorLocalWin, &out->cursorCanvasPt, &out->dpiScale, &out->cursorFailReason);
    }
}

void SnapshotDocumentViewsSeh(
    unsigned char* base,
    const NativeShared* docSp,
    CanvasFlip::WholeCanvasSnapshot* outSnap,
    bool applyBrushPin,
    int editMode,
    POINT cursorScreen) noexcept
{
    outSnap->Clear();
    if (!base || !docSp || !docSp->object) return;

    __try {
        auto getViewContainer = reinterpret_cast<DocGetViewContainerFn>(base + g_binding.rvaDocGetViewContainer);
        auto lookupView = reinterpret_cast<ViewLookupByPropFn>(base + g_binding.rvaViewLookupByProp);
        auto getCanvasView = reinterpret_cast<ViewGetCanvasViewFn>(base + g_binding.rvaViewGetCanvasView);
        auto getPropId = reinterpret_cast<GetPropIdFn>(base + g_binding.rvaGetPropId);
        auto getRect = reinterpret_cast<PwViewGetRectFn>(base + g_binding.rvaPwViewGetRect);
        auto getCanvas = reinterpret_cast<GetCanvasObjFn>(base + g_binding.rvaGetCanvasObj);
        auto getWidth = reinterpret_cast<GetCanvasDimFn>(base + g_binding.rvaGetCanvasWidth);
        auto getHeight = reinterpret_cast<GetCanvasDimFn>(base + g_binding.rvaGetCanvasHeight);

        NativeShared docCopy = RetainNative(*docSp);
        NativeShared container{nullptr, nullptr};
        getViewContainer(&container, &docCopy);
        if (!container.object) {
            ReleaseNativeShared(container);
            return;
        }

        const uintptr_t viewPropRvas[2] = {g_binding.rvaPropMainView, g_binding.rvaPropSecView};
        for (int i = 0; i < 2; ++i) {
            NativeShared contCopy = RetainNative(container);
            NativeShared viewSp{nullptr, nullptr};
            const int propId = getPropId(base + viewPropRvas[i]);
            lookupView(&contCopy, propId, &viewSp);
            if (viewSp.object) {
                const uintptr_t viewKey = reinterpret_cast<uintptr_t>(viewSp.object);
                NativeShared viewForCanvasView = RetainNative(viewSp);
                NativeShared canvasViewSp{nullptr, nullptr};
                // ViewGetCanvasView consumes viewForCanvasView's refcount.
                getCanvasView(&canvasViewSp, &viewForCanvasView);
                if (canvasViewSp.object) {
                    const uint64_t packed = *reinterpret_cast<const uint64_t*>(
                        static_cast<const unsigned char*>(canvasViewSp.object) + g_binding.offCanvasViewScroll);
                    outSnap->Record(viewKey, packed);
                }
                ReleaseNativeShared(canvasViewSp);

                // When this WholeCanvasTransformed was triggered by Edit -> Rotate/Flip Canvas
                // in BrushCursor mode, canvasView's pre-flip scrollOffset & inverse transform are
                // still intact right here (before g_origOnWholeCanvasTransformed runs ApplyViewInfo).
                if (applyBrushPin && editMode >= 0 && editMode <= 4) {
                    CanvasFlip::RectI rc{};
                    getRect(viewSp.object, &rc);
                    CanvasFlip::Point2d localWin{}, canvasPt{};
                    double dpi = 1.0;
                    const char* failReason = nullptr;
                    if (rc.right > rc.left && rc.bottom > rc.top &&
                        ProbeCursorAtScreenPointSeh(base, &viewSp, rc, cursorScreen, &localWin, &canvasPt, &dpi, &failReason)) {
                        NativeShared viewForCanvas = RetainNative(viewSp);
                        NativeShared canvasSp{nullptr, nullptr};
                        getCanvas(&canvasSp, &viewForCanvas);
                        if (canvasSp.object) {
                            const int curW = getWidth(canvasSp.object);
                            const int curH = getHeight(canvasSp.object);
                            double preW = 0.0, preH = 0.0;
                            CanvasFlip::Point2d transformed{};
                            if (CanvasFlip::PreTransformCanvasDimensions(
                                    static_cast<double>(curW), static_cast<double>(curH), editMode, preW, preH) &&
                                CanvasFlip::TransformCanvasPoint(canvasPt, preW, preH, editMode, transformed)) {
                                outSnap->RecordBrushPin(viewKey, transformed, localWin, dpi);
                            }
                        }
                        ReleaseNativeShared(canvasSp);
                    }
                }
            }
            ReleaseNativeShared(viewSp);
        }

        ReleaseNativeShared(container);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        outSnap->Clear();
    }
}

bool RestoreViewScrollAndClearResetPropSeh(
    unsigned char* base,
    const NativeShared* viewSp,
    uint64_t packedOffset) noexcept
{
    if (!base || !viewSp || !viewSp->object) return false;
    bool restored = false;
    __try {
        auto getCanvasView = reinterpret_cast<ViewGetCanvasViewFn>(base + g_binding.rvaViewGetCanvasView);
        auto setScrollOffset = reinterpret_cast<SetScrollOffsetFn>(base + g_binding.rvaSetScrollOffset);
        auto getPropId = reinterpret_cast<GetPropIdFn>(base + g_binding.rvaGetPropId);
        auto setIntProp = reinterpret_cast<SetIntPropFn>(base + g_binding.rvaSetIntProp);

        NativeShared viewCopy1 = RetainNative(*viewSp);
        NativeShared canvasViewSp{nullptr, nullptr};
        getCanvasView(&canvasViewSp, &viewCopy1);
        if (canvasViewSp.object) {
            setScrollOffset(canvasViewSp.object, packedOffset);
            restored = true;
        }
        ReleaseNativeShared(canvasViewSp);

        // Clear PROP_RESET_SCROLL so OnViewPropertyChanged(PROP_VIEWINFO)
        // skips its second SetScrollOffset(0, 0), while still running
        // ApplyViewInfo, UpdateScrollBars, render-matrix rebuild, and invalidation.
        NativeShared viewCopy2 = RetainNative(*viewSp);
        const int resetPropId = getPropId(base + g_binding.rvaPropResetScroll);
        setIntProp(&viewCopy2, resetPropId, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        restored = false;
    }
    return restored;
}

bool RestoreRawViewScrollSeh(
    unsigned char* base,
    void* pwViewObj,
    uint64_t packedOffset) noexcept
{
    if (!base || !pwViewObj) return false;
    bool restored = false;
    __try {
        auto toShared = reinterpret_cast<PwViewToSharedFn>(base + g_binding.rvaPwViewToShared);
        auto getCanvasView = reinterpret_cast<ViewGetCanvasViewFn>(base + g_binding.rvaViewGetCanvasView);
        auto setScrollOffset = reinterpret_cast<SetScrollOffsetFn>(base + g_binding.rvaSetScrollOffset);

        NativeShared viewSp{nullptr, nullptr};
        toShared(pwViewObj, &viewSp);
        if (!viewSp.object) {
            ReleaseNativeShared(viewSp);
            return false;
        }
        NativeShared canvasViewSp{nullptr, nullptr};
        // ViewGetCanvasView consumes viewSp's refcount.
        getCanvasView(&canvasViewSp, &viewSp);
        viewSp.object = nullptr;
        viewSp.control = nullptr;
        if (canvasViewSp.object) {
            setScrollOffset(canvasViewSp.object, packedOffset);
            restored = true;
        }
        ReleaseNativeShared(canvasViewSp);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        restored = false;
    }
    return restored;
}

struct CanvasViewCacheProbe {
    bool ok = false;
    bool secondaryActive = false;
    bool hasValidPrimary = false;
    uintptr_t mipmap28 = 0;
    uintptr_t mipmap38 = 0;
    int32_t formatA = 0;
    int32_t formatB = 0;
    uint64_t displayHash = 0;
    NativeShared primaryCache{nullptr, nullptr};
    int32_t totalWidth = 0;
    int32_t totalHeight = 0;
};

bool ProbeCanvasViewCacheSeh(void* canvasView, CanvasViewCacheProbe* out) noexcept {
    if (!canvasView || !out) return false;
    *out = CanvasViewCacheProbe{};
    __try {
        const auto* base = static_cast<const unsigned char*>(canvasView);
        out->mipmap28 = *reinterpret_cast<const uintptr_t*>(base + OFFSET_CANVAS_VIEW_MIPMAP_28);
        out->mipmap38 = *reinterpret_cast<const uintptr_t*>(base + OFFSET_CANVAS_VIEW_MIPMAP_38);
        out->primaryCache = *reinterpret_cast<const NativeShared*>(base + OFFSET_CANVAS_VIEW_PRIMARY_CACHE);
        const void* secObj = *reinterpret_cast<void* const*>(base + OFFSET_CANVAS_VIEW_SECONDARY_CACHE);
        out->secondaryActive = (secObj != nullptr);
        out->formatB = *reinterpret_cast<const int32_t*>(base + OFFSET_CANVAS_VIEW_FORMAT_B);
        out->formatA = *reinterpret_cast<const int32_t*>(base + OFFSET_CANVAS_VIEW_FORMAT_A);
        // Hash 40-byte PWCanvasView display-option block so any
        // color-profile / grid / tone preview change invalidates cached flip surfaces.
        uint64_t h = 14695981039346656037ull;
        const unsigned char* opt = base + g_binding.offCanvasViewDisplayOpt;
        for (size_t i = 0; i < SIZE_CANVAS_VIEW_DISPLAY_OPT; ++i) {
            h ^= static_cast<uint64_t>(opt[i]);
            h *= 1099511628211ull;
        }
        out->displayHash = h;
        if (out->primaryCache.object && out->primaryCache.control) {
            const auto* c = static_cast<const unsigned char*>(out->primaryCache.object);
            out->totalWidth = *reinterpret_cast<const int32_t*>(c + OFFSET_CACHE_TOTAL_WIDTH);
            out->totalHeight = *reinterpret_cast<const int32_t*>(c + OFFSET_CACHE_TOTAL_HEIGHT);
            const auto surf = *reinterpret_cast<const NativeShared*>(c + OFFSET_CACHE_SURFACE);
            const auto* vr = reinterpret_cast<const int32_t*>(c + OFFSET_CACHE_VALID_RECT);
            out->hasValidPrimary =
                surf.object != nullptr && surf.control != nullptr &&
                out->totalWidth > 0 && out->totalHeight > 0 &&
                vr[2] > vr[0] && vr[3] > vr[1];
        }
        out->ok = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *out = CanvasViewCacheProbe{};
    }
    return out->ok;
}

bool WriteCanvasViewPrimaryCacheSeh(void* canvasView, NativeShared value) noexcept {
    if (!canvasView) return false;
    __try {
        auto* slot = reinterpret_cast<NativeShared*>(
            static_cast<unsigned char*>(canvasView) + OFFSET_CANVAS_VIEW_PRIMARY_CACHE);
        *slot = value;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void ReleaseNativeSharedBatch(NativeShared* items, size_t count) noexcept {
    for (size_t i = 0; i < count; ++i) {
        ReleaseNativeShared(items[i]);
    }
}

void UpdateSurfaceCacheAtomicsLocked() noexcept {
    size_t occ = 0;
    size_t clean = 0;
    for (const auto& s : g_surfaceCache.slots) {
        if (s.occupied) {
            ++occ;
            if (!s.dirty) ++clean;
        }
    }
    g_surfaceCacheOccupied.store(occ, std::memory_order_release);
    g_surfaceCacheCleanCount.store(clean, std::memory_order_release);
}

void ClearSurfaceCache(bool allowNativeRelease) noexcept {
    NativeShared toRelease[CanvasFlip::FlipSurfaceCache<NativeShared>::kMaxSlots]{};
    size_t releaseCount = 0;
    {
        std::lock_guard<std::mutex> lock(g_surfaceCacheMutex);
        releaseCount = g_surfaceCache.ClearAll(toRelease, _countof(toRelease));
        UpdateSurfaceCacheAtomicsLocked();
    }
    if (allowNativeRelease && releaseCount > 0) {
        ReleaseNativeSharedBatch(toRelease, releaseCount);
    }
}

void ClearFlipCache() noexcept {
    std::lock_guard<std::mutex> lock(g_cacheMutex);
    for (auto& e : g_cache) e = CanvasFlip::FlipCacheEntry{};
}

void ResetHoldThrottle() noexcept {
    std::lock_guard<std::mutex> lock(g_holdMutex);
    g_holdThrottle.Reset();
}

void ClearPendingEditFlip() noexcept {
    std::lock_guard<std::mutex> lock(g_editFlipMutex);
    g_pendingEditFlip.Clear();
}

void ClearPendingPostApply() noexcept {
    std::lock_guard<std::mutex> lock(g_postApplyMutex);
    g_pendingPostApply.Clear();
}

inline uint32_t ReadCurrentKeyModifiers() noexcept {
    uint32_t mods = 0;
    if ((GetKeyState(VK_MENU) & 0x8000) != 0) mods |= 1u;
    if ((GetKeyState(VK_SHIFT) & 0x8000) != 0) mods |= 2u;
    if ((GetKeyState(VK_CONTROL) & 0x8000) != 0) mods |= 4u;
    return mods;
}

inline uint32_t ExtractStableKeyCode(WPARAM wp, LPARAM lp) noexcept {
    // Hardware scanCode + extended bit stays identical between WM_KEYDOWN(VK_PROCESSKEY=0xE5)
    // under Chinese/Japanese IME and WM_KEYUP(real VK); fall back to VK for synthetic/ExpressKey
    // messages that omit scanCode.
    const uint32_t scan = static_cast<uint32_t>((static_cast<uintptr_t>(lp) >> 16) & 0xFFu);
    const uint32_t ext = static_cast<uint32_t>((static_cast<uintptr_t>(lp) >> 24) & 1u);
    if (scan != 0) {
        return 0x10000u | (ext << 8) | scan;
    }
    return static_cast<uint32_t>(wp & 0xFFFFu);
}

uint32_t ClampHoldIntervalMs(uint32_t ms) noexcept {
    return (ms > CanvasFlipModule::kMaxHoldIntervalMs) ? CanvasFlipModule::kMaxHoldIntervalMs : ms;
}

uint32_t ReadHoldIntervalFromIni(const wchar_t* ini) noexcept {
    if (!ini || !ini[0]) return CanvasFlipModule::kDefaultHoldIntervalMs;
    wchar_t buf[32]{};
    const DWORD n = GetPrivateProfileStringW(L"CanvasFlip", L"HoldIntervalMs", L"", buf, _countof(buf), ini);
    if (n == 0) return CanvasFlipModule::kDefaultHoldIntervalMs;
    const wchar_t* p = buf;
    while (*p == L' ' || *p == L'\t') ++p;
    if (*p < L'0' || *p > L'9') return CanvasFlipModule::kDefaultHoldIntervalMs;
    uint64_t val = 0;
    while (*p >= L'0' && *p <= L'9') {
        val = val * 10 + static_cast<uint64_t>(*p - L'0');
        if (val > CanvasFlipModule::kMaxHoldIntervalMs) {
            val = CanvasFlipModule::kMaxHoldIntervalMs;
        }
        ++p;
    }
    while (*p == L' ' || *p == L'\t') ++p;
    if (*p != L'\0') return CanvasFlipModule::kDefaultHoldIntervalMs;
    return static_cast<uint32_t>(val);
}

bool AllowShortcutFlipInternal(uint64_t holdIntervalMs) noexcept {
    // Flip repeat throttle stays active even when Smart Flip pivot is OFF so
    // long-press View Flip never queues busy-cursor storms; 0 ms disables throttling.
    if (!nativeCallbacksActive.load(std::memory_order_acquire) || holdIntervalMs == 0) {
        return true;
    }
    const uint64_t nowMs = GetTickCount64();
    if (!g_keyScope.active) {
        bool allow = true;
        {
            std::lock_guard<std::mutex> lock(g_holdMutex);
            allow = g_holdThrottle.ShouldAllowAsyncShortcutFlip(nowMs, holdIntervalMs);
        }
        if (!allow) {
            g_asyncSuppressedCount.fetch_add(1, std::memory_order_relaxed);
            if (CspVerboseDiagnostics()) {
                CspIdleLog("CanvasFlip: suppressed queued async long-press shortcut repeat.");
            }
        }
        return allow;
    }
    if (g_keyScope.decision != 0) {
        return g_keyScope.decision > 0;
    }
    bool allow = true;
    {
        std::lock_guard<std::mutex> lock(g_holdMutex);
        allow = g_holdThrottle.ShouldAllowShortcutFlip(
            g_keyScope.keyCode, g_keyScope.modifiers, g_keyScope.isRepeat, nowMs, holdIntervalMs);
    }
    g_keyScope.decision = allow ? 1 : -1;
    if (!allow && CspVerboseDiagnostics()) {
        char line[140];
        sprintf_s(line, "CanvasFlip: suppressed long-press shortcut repeat (key=0x%x mod=0x%x).",
                  g_keyScope.keyCode, g_keyScope.modifiers);
        CspIdleLog(line);
    }
    return allow;
}

// CSP 5.1.5 dispatches global keyboard shortcuts inside PWOSApp::PreTranslateKeyMessage
// (RVA 0x1b1f9a0) BEFORE TranslateMessage / DispatchMessageW, so hooking 0x1b1f9a0 sees
// every shortcut WM_KEYDOWN / WM_KEYUP (including those that consume the message and
// never reach PWOSWindow::OnKeyCallback @ 0x1a01720).
int HookPreTranslateKeyMsg(const MSG* msg) {
    if (!nativeCallbacksActive.load(std::memory_order_acquire) || !msg) {
        return g_origPreTranslateKeyMsg(msg);
    }
    const UINT m = msg->message;
    if (m == WM_KEYDOWN || m == WM_SYSKEYDOWN) {
        g_keyDownEvents.fetch_add(1, std::memory_order_relaxed);
        const uint32_t keyCode = ExtractStableKeyCode(msg->wParam, msg->lParam);
        const uint32_t mods = ReadCurrentKeyModifiers();
        const bool osRepeat = ((static_cast<uintptr_t>(msg->lParam) & (static_cast<uintptr_t>(1) << 30)) != 0);
        const uint32_t repeatCount = static_cast<uint32_t>(msg->lParam & 0xFFFF);
        const uint64_t nowMs = GetTickCount64();
        const uint64_t holdLimitMs = g_holdIntervalMs.load(std::memory_order_acquire);
        bool isRepeat = false;
        bool dropRepeatEarly = false;
        {
            std::lock_guard<std::mutex> lock(g_holdMutex);
            isRepeat = g_holdThrottle.OnKeyDown(keyCode, mods, osRepeat, repeatCount, nowMs);
            if (osRepeat && holdLimitMs > 0) {
                dropRepeatEarly = g_holdThrottle.ShouldSuppressRepeatAtKeyCallback(
                    keyCode, mods, osRepeat, nowMs, holdLimitMs);
            }
        }
        if (dropRepeatEarly) {
            g_keyCallbackSuppressedCount.fetch_add(1, std::memory_order_relaxed);
            return 1; // Consumed before shortcut dispatch & TranslateMessage/DispatchMessageW
        }
        KeyShortcutScopeGuard scope(keyCode, mods, isRepeat);
        return g_origPreTranslateKeyMsg(msg);
    }
    if (m == WM_KEYUP || m == WM_SYSKEYUP) {
        const uint32_t vk = static_cast<uint32_t>(msg->wParam & 0xFFFFu);
        const uint32_t keyCode = ExtractStableKeyCode(msg->wParam, msg->lParam);
        uint32_t modsAfter = ReadCurrentKeyModifiers();
        if (vk == VK_MENU) modsAfter &= ~1u;
        else if (vk == VK_SHIFT) modsAfter &= ~2u;
        else if (vk == VK_CONTROL) modsAfter &= ~4u;
        const uint64_t nowMs = GetTickCount64();
        {
            std::lock_guard<std::mutex> lock(g_holdMutex);
            g_holdThrottle.OnKeyUp(keyCode, modsAfter, nowMs);
        }
        return g_origPreTranslateKeyMsg(msg);
    }
    return g_origPreTranslateKeyMsg(msg);
}

void HookCanvasViewSetTransform(void* canvasView, double scale, double rotateDeg, int flipH, int flipV) {
    if (!g_origCanvasViewSetTransform) return;
    // Flip surface cache stays active even when Smart Flip pivot is OFF so View Flip
    // keeps instant cached redraw performance in both native-pivot and smart-pivot modes.
    if (!nativeCallbacksActive.load(std::memory_order_acquire) || !canvasView) {
        g_origCanvasViewSetTransform(canvasView, scale, rotateDeg, flipH, flipV);
        return;
    }
    // Filter strictly to real document canvas views driven by ApplyViewInfo (0x2aa88a0)
    // so thumbnail / SubView / 3D preview PWCanvasView::SetTransform calls never evict
    // the main canvas from tracked views or clear pending flip hints.
    if (!g_inApplyViewInfo) {
        g_otherSetTransformCalls.fetch_add(1, std::memory_order_relaxed);
        g_origCanvasViewSetTransform(canvasView, scale, rotateDeg, flipH, flipV);
        return;
    }
    g_applySetTransformCalls.fetch_add(1, std::memory_order_relaxed);

    if (g_uiThreadId.load(std::memory_order_relaxed) == 0) {
        g_uiThreadId.store(GetCurrentThreadId(), std::memory_order_release);
    }
    if (g_applyPwViewObj) {
        RecordTrackedCanvasView(g_applyPwViewObj, canvasView, scale, rotateDeg, flipH, flipV);
    }

    const uintptr_t cvKey = reinterpret_cast<uintptr_t>(canvasView);
    const uint64_t scaleBits = DoubleBits(scale);
    const int64_t rotKey = CanvasFlip::QuantizeRotateDeg(rotateDeg);
    const int64_t canonRotKey = CanvasFlip::CanonicalFlipRotateKey(rotKey);
    const uint8_t newFlipMask = static_cast<uint8_t>((flipH ? 1u : 0u) | (flipV ? 2u : 0u));

    CanvasFlip::Axis hintAxis = g_viewFlipCtx.axis;
    if (hintAxis == CanvasFlip::Axis::None && !g_wholeCanvasCtx.active) {
        const auto pAxis = static_cast<CanvasFlip::Axis>(g_pendingViewFlipAxis.load(std::memory_order_acquire));
        if (pAxis == CanvasFlip::Axis::Horz || pAxis == CanvasFlip::Axis::Vert) {
            const uint64_t pMs = g_pendingViewFlipMs.load(std::memory_order_acquire);
            const uint64_t nowMs = GetTickCount64();
            if (pMs != 0 && nowMs >= pMs && (nowMs - pMs) <= 1500) {
                hintAxis = pAxis;
            }
        }
    }

    CanvasViewCacheProbe before{};
    const bool probedBefore = !g_wholeCanvasCtx.active && ProbeCanvasViewCacheSeh(canvasView, &before);
    CanvasFlip::Axis detectedAxis = CanvasFlip::Axis::None;
    {
        NativeShared toRelease[CanvasFlip::FlipSurfaceCache<NativeShared>::kMaxSlots]{};
        CanvasFlip::FlipSurfaceCache<NativeShared>::BeginResult beginRes{};
        if (probedBefore) {
            std::lock_guard<std::mutex> lock(g_surfaceCacheMutex);
            detectedAxis = g_surfaceCache.DetectViewFlipAxis(
                cvKey,
                scaleBits,
                canonRotKey,
                newFlipMask,
                before.mipmap28,
                before.mipmap38,
                before.formatA,
                before.formatB,
                hintAxis,
                before.displayHash);
            if (detectedAxis != CanvasFlip::Axis::None) {
                beginRes = g_surfaceCache.BeginViewFlip(
                    cvKey,
                    detectedAxis,
                    scaleBits,
                    rotKey,
                    canonRotKey,
                    newFlipMask,
                    before.mipmap28,
                    before.mipmap38,
                    before.formatA,
                    before.formatB,
                    before.hasValidPrimary,
                    before.totalWidth,
                    before.totalHeight,
                    before.primaryCache,
                    before.secondaryActive,
                    toRelease,
                    _countof(toRelease),
                    before.displayHash);
                UpdateSurfaceCacheAtomicsLocked();
            }
        }
        if (detectedAxis != CanvasFlip::Axis::None && beginRes.detachedCurrent) {
            // Ownership of before.primaryCache was transferred to g_surfaceCache.
            // On predicted hit: write nullptr so native allocates a 48-byte empty
            // placeholder (0 pixel bytes) until EndViewFlipAndTakeMatch installs the hit.
            // On predicted miss with a parked dirty cache: install recycledHandle so
            // native SetTransform reuses the existing CanvasViewCache object in-place!
            const NativeShared nextPrimary = beginRes.hasRecycledForNative
                ? beginRes.recycledHandle
                : NativeShared{nullptr, nullptr};
            if (!WriteCanvasViewPrimaryCacheSeh(canvasView, nextPrimary)) {
                // Defensive rollback if memory write unexpectedly faulted.
                if (beginRes.hasRecycledForNative) {
                    NativeShared rec = beginRes.recycledHandle;
                    ReleaseNativeShared(rec);
                }
                NativeShared rollback[CanvasFlip::FlipSurfaceCache<NativeShared>::kMaxSlots]{};
                size_t rbCount = 0;
                {
                    std::lock_guard<std::mutex> lock(g_surfaceCacheMutex);
                    rbCount = g_surfaceCache.EvictView(cvKey, rollback, _countof(rollback));
                    UpdateSurfaceCacheAtomicsLocked();
                }
                // Release any OTHER evicted slot, but NOT before.primaryCache which
                // is still owned by [canvasView + 0x1348].
                for (size_t i = 0; i < rbCount; ++i) {
                    if (rollback[i].object != before.primaryCache.object ||
                        rollback[i].control != before.primaryCache.control) {
                        ReleaseNativeShared(rollback[i]);
                    }
                }
            }
        }
        ReleaseNativeSharedBatch(toRelease, beginRes.releasedCount);
    }

    if (detectedAxis == CanvasFlip::Axis::None) {
        g_pendingViewFlipAxis.store(static_cast<int>(CanvasFlip::Axis::None), std::memory_order_release);
        g_origCanvasViewSetTransform(canvasView, scale, rotateDeg, flipH, flipV);
        CanvasViewCacheProbe after{};
        if (ProbeCanvasViewCacheSeh(canvasView, &after)) {
            std::lock_guard<std::mutex> lock(g_surfaceCacheMutex);
            g_surfaceCache.OnNonFlipTransform(
                cvKey,
                scaleBits,
                rotKey,
                canonRotKey,
                newFlipMask,
                after.mipmap28,
                after.mipmap38,
                after.formatA,
                after.formatB,
                reinterpret_cast<uintptr_t>(after.primaryCache.object),
                after.displayHash);
            UpdateSurfaceCacheAtomicsLocked();
        }
        return;
    }

    g_origCanvasViewSetTransform(canvasView, scale, rotateDeg, flipH, flipV);

    CanvasViewCacheProbe after{};
    if (!ProbeCanvasViewCacheSeh(canvasView, &after)) {
        return;
    }

    NativeShared matched{nullptr, nullptr};
    bool hit = false;
    {
        std::lock_guard<std::mutex> lock(g_surfaceCacheMutex);
        hit = g_surfaceCache.EndViewFlipAndTakeMatch(
            cvKey,
            scaleBits,
            rotKey,
            canonRotKey,
            newFlipMask,
            after.mipmap28,
            after.mipmap38,
            after.formatA,
            after.formatB,
            after.totalWidth,
            after.totalHeight,
            after.secondaryActive,
            reinterpret_cast<uintptr_t>(after.primaryCache.object),
            &ExtractNativeSharedObj,
            matched,
            after.displayHash);
        UpdateSurfaceCacheAtomicsLocked();
    }

    if (hit && matched.object && matched.control) {
        if (WriteCanvasViewPrimaryCacheSeh(canvasView, matched)) {
            NativeShared tempPlaceholder = after.primaryCache;
            ReleaseNativeShared(tempPlaceholder);
        } else {
            ReleaseNativeShared(matched);
        }
    }
}

void HookCanvasViewDtor(void* canvasView) {
    if (!canvasView || !nativeCallbacksActive.load(std::memory_order_acquire)) {
        g_origCanvasViewDtor(canvasView);
        return;
    }
    EvictTrackedCanvasView(canvasView);
    NativeShared toRelease[CanvasFlip::FlipSurfaceCache<NativeShared>::kMaxSlots]{};
    size_t releaseCount = 0;
    {
        std::lock_guard<std::mutex> lock(g_surfaceCacheMutex);
        releaseCount = g_surfaceCache.OnCanvasViewDestroyed(
            reinterpret_cast<uintptr_t>(canvasView), toRelease, _countof(toRelease));
        UpdateSurfaceCacheAtomicsLocked();
    }
    ReleaseNativeSharedBatch(toRelease, releaseCount);
    g_origCanvasViewDtor(canvasView);
}

void HookMipmapInvalidateRect(void* mipmap, const void* rect, int includeLevel0) {
    // Lock-free fast path when disabled or when no clean flip surface is cached.
    if (g_surfaceCacheCleanCount.load(std::memory_order_acquire) != 0 && mipmap) {
        std::lock_guard<std::mutex> lock(g_surfaceCacheMutex);
        if (g_surfaceCache.MarkDirtyByMipmap(reinterpret_cast<uintptr_t>(mipmap)) > 0) {
            UpdateSurfaceCacheAtomicsLocked();
        }
    }
    g_origMipmapInvalidateRect(mipmap, rect, includeLevel0);
}

void HookCacheEnsureRect(void* cache, const void* rect, int force, int recreate) {
    g_origCacheEnsureRect(cache, rect, force, recreate);
    // Only invalidate parked opposite-flip surfaces on explicit cache recreation/resize
    // (recreate != 0). CSP's progressive tile-refinement timer (0x2aa7700 -> 0x2aa7850)
    // and viewport redraws (0x2a9bda0 / 0x2aaaf20) pass force=1, recreate=0 on every
    // flip even when zero canvas pixels changed; document edits invalidate via
    // HookMipmapInvalidateRect (0x255efe0) & HookOnWholeCanvasTransformed, and display
    // option changes (0x24726c0) invalidate via displayHash.
    if (recreate == 0 ||
        g_surfaceCacheCleanCount.load(std::memory_order_acquire) == 0 ||
        !nativeCallbacksActive.load(std::memory_order_acquire)) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_surfaceCacheMutex);
    if (g_surfaceCache.MarkDirtyByLiveCache(reinterpret_cast<uintptr_t>(cache)) > 0) {
        UpdateSurfaceCacheAtomicsLocked();
    }
}

CanvasFlip::Point2d* HookGetViewportCenterInCanvasCoords(
    CanvasFlip::Point2d* outRet,
    NativeShared* viewByVal)
{
    // Smart Flip switch & WindowCenter mode gate BOTH View Flip smart pivot (Path A) AND Whole-Canvas
    // scroll preservation (Path B) so turning OFF Smart Flip or choosing "以窗口中心翻转" restores 100%
    // native CSP flip positioning while keeping FlipSurfaceCache + ShortcutHoldThrottle active.
    if (!nativeCallbacksActive.load(std::memory_order_acquire) ||
        !g_enabled.load(std::memory_order_acquire) ||
        g_pivotMode.load(std::memory_order_acquire) == static_cast<int>(CanvasFlipModule::PivotMode::WindowCenter) ||
        !g_hostBase ||
        !viewByVal ||
        !viewByVal->object) {
        return g_origGetViewportCenter(outRet, viewByVal);
    }

    // Path B: Whole-canvas Flip/Rotate (Edit -> Rotate/Flip Canvas & Undo/Redo).
    // OnViewPropertyChanged(PROP_790) resets scrollOffset to (0, 0) at 0x2ab3924
    // immediately before calling GetViewportCenterInCanvasCoords at 0x2ab3973.
    // Restore the pre-flip scrollOffset and clear PROP_768 right here so CSP
    // computes a valid pivot and never flashes or snaps the canvas to window center.
    if (g_wholeCanvasCtx.active) {
        const auto viewKey = reinterpret_cast<uintptr_t>(viewByVal->object);
        if (const auto* snap = g_wholeCanvasCtx.Find(viewKey)) {
            RestoreViewScrollAndClearResetPropSeh(g_hostBase, viewByVal, snap->savedPackedOffset);
        }
        return g_origGetViewportCenter(outRet, viewByVal);
    }

    // Path A: View Flip Smart Pivot (SmartCenter / BrushCursor).
    const CanvasFlip::Axis axis = g_viewFlipCtx.axis;
    const bool optimizeViewFlip = (axis != CanvasFlip::Axis::None);

    // Probe geometry BEFORE calling original, because original consumes viewByVal's refcount.
    ProbedViewGeometry geom{};
    if (optimizeViewFlip) {
        ProbeViewGeometrySeh(g_hostBase, viewByVal, &geom);
    }

    CanvasFlip::Point2d* result = g_origGetViewportCenter(outRet, viewByVal);
    if (!optimizeViewFlip || !geom.ok || !result) {
        return result;
    }

    CanvasFlip::SmartPivotResult decision{};
    {
        std::lock_guard<std::mutex> lock(g_cacheMutex);
        CanvasFlip::FlipCacheEntry* slot = nullptr;
        CanvasFlip::FlipCacheEntry* oldest = &g_cache[0];
        for (auto& entry : g_cache) {
            if (entry.valid && entry.viewKey == geom.viewKey) {
                slot = &entry;
                break;
            }
            if (!entry.valid) {
                if (oldest->valid) oldest = &entry;
            } else if (oldest->valid && entry.stamp < oldest->stamp) {
                oldest = &entry;
            }
        }
        const bool useBrushMode =
            g_pivotMode.load(std::memory_order_acquire) == static_cast<int>(CanvasFlipModule::PivotMode::BrushCursor) &&
            geom.hasCursor;
        if (useBrushMode) {
            decision = CanvasFlip::ComputeBrushPivot(
                axis,
                geom.viewKey,
                geom.canvasW,
                geom.canvasH,
                geom.viewport,
                geom.p00Win,
                geom.pW0Win,
                geom.p0HWin,
                geom.cursorLocalWin,
                geom.cursorCanvasPt,
                *result,
                slot,
                ++g_cacheTick);
        } else {
            decision = CanvasFlip::ComputeSmartPivot(
                axis,
                geom.viewKey,
                geom.canvasW,
                geom.canvasH,
                geom.viewport,
                geom.p00Win,
                geom.pW0Win,
                geom.p0HWin,
                *result,
                slot,
                ++g_cacheTick);
        }
        if (decision.nextState.valid) {
            *(slot ? slot : oldest) = decision.nextState;
        }
    }

    *result = decision.pivotCanvas;
    if (decision.usedBrushCursor) {
        g_viewFlipCtx.inPlaceViewKey = geom.viewKey;
        g_viewFlipCtx.preserveScroll = false;
        g_viewFlipCtx.pinToTarget = true;
        g_viewFlipCtx.pinCanvasPt = decision.pivotCanvas;
        g_viewFlipCtx.pinTargetWin = geom.cursorLocalWin;
        g_viewFlipCtx.pinDpiScale = geom.dpiScale;
        {
            std::lock_guard<std::mutex> lock(g_postApplyMutex);
            g_pendingPostApply.ArmPinToTarget(
                geom.viewKey, decision.pivotCanvas, geom.cursorLocalWin, geom.dpiScale, GetTickCount64());
        }
    } else if (decision.usedCanvasCenter && geom.hasScroll) {
        g_viewFlipCtx.inPlaceViewKey = geom.viewKey;
        g_viewFlipCtx.inPlaceSavedOffset = geom.packedScrollOffset;
        g_viewFlipCtx.preserveScroll = true;
        g_viewFlipCtx.pinToTarget = false;
        {
            std::lock_guard<std::mutex> lock(g_postApplyMutex);
            g_pendingPostApply.ArmPreserveScroll(geom.viewKey, geom.packedScrollOffset, GetTickCount64());
        }
    } else {
        g_viewFlipCtx.preserveScroll = false;
        g_viewFlipCtx.pinToTarget = false;
        ClearPendingPostApply();
    }

    if (CspVerboseDiagnostics()) {
        char line[320];
        sprintf_s(
            line,
            "CanvasFlip View %s: mode=%s reused=%d hasCursor=%d reason=%s canvas=%.0fx%.0f cursor=(%.1f,%.1f) pivot=(%.2f,%.2f)",
            axis == CanvasFlip::Axis::Horz ? "Horz" : "Vert",
            decision.usedBrushCursor ? "brush-cursor" : (decision.usedCanvasCenter ? "canvas-center" : "viewport-center"),
            decision.reusedFromCache ? 1 : 0,
            geom.hasCursor ? 1 : 0,
            geom.cursorFailReason ? geom.cursorFailReason : "ok",
            geom.canvasW,
            geom.canvasH,
            geom.cursorLocalWin.x,
            geom.cursorLocalWin.y,
            result->x,
            result->y);
        CspIdleLog(line);
    }
    return result;
}

void HookSetReverseHorz(NativeShared* viewByVal, int enable) {
    if (!nativeCallbacksActive.load(std::memory_order_acquire)) {
        g_origSetReverseHorz(viewByVal, enable);
        return;
    }
    g_setRevHorzCalls.fetch_add(1, std::memory_order_relaxed);
    if (!AllowShortcutFlipInternal(g_holdIntervalMs.load(std::memory_order_acquire))) {
        if (viewByVal) ReleaseNativeShared(*viewByVal);
        return;
    }
    ClearPendingEditFlip();
    g_pendingViewFlipMs.store(GetTickCount64(), std::memory_order_release);
    g_pendingViewFlipAxis.store(static_cast<int>(CanvasFlip::Axis::Horz), std::memory_order_release);
    ViewFlipScope scope(CanvasFlip::Axis::Horz);
    g_origSetReverseHorz(viewByVal, enable);
}

void HookSetReverseVert(NativeShared* viewByVal, int enable) {
    if (!nativeCallbacksActive.load(std::memory_order_acquire)) {
        g_origSetReverseVert(viewByVal, enable);
        return;
    }
    g_setRevVertCalls.fetch_add(1, std::memory_order_relaxed);
    if (!AllowShortcutFlipInternal(g_holdIntervalMs.load(std::memory_order_acquire))) {
        if (viewByVal) ReleaseNativeShared(*viewByVal);
        return;
    }
    ClearPendingEditFlip();
    g_pendingViewFlipMs.store(GetTickCount64(), std::memory_order_release);
    g_pendingViewFlipAxis.store(static_cast<int>(CanvasFlip::Axis::Vert), std::memory_order_release);
    ViewFlipScope scope(CanvasFlip::Axis::Vert);
    g_origSetReverseVert(viewByVal, enable);
}

void HookOnWholeCanvasTransformed(NativeShared* docByVal) {
    if (!nativeCallbacksActive.load(std::memory_order_acquire) ||
        !g_hostBase ||
        !docByVal ||
        !docByVal->object) {
        g_origOnWholeCanvasTransformed(docByVal);
        return;
    }
    g_wholeCanvasCalls.fetch_add(1, std::memory_order_relaxed);

    // Always invalidate cached View Flip surfaces before Edit -> Rotate/Flip Canvas
    // modifies document pixels (even when Smart Flip is OFF) to guarantee 0 stale pixels.
    g_pendingViewFlipAxis.store(static_cast<int>(CanvasFlip::Axis::None), std::memory_order_release);
    ClearPendingPostApply();
    ClearSurfaceCache(true);

    // When Smart Flip is OFF or WindowCenter (native flip) is selected, do NOT preserve
    // scrollOffset — restore 100% native CSP Edit -> Rotate/Flip Canvas behavior.
    if (!g_enabled.load(std::memory_order_acquire) ||
        g_pivotMode.load(std::memory_order_acquire) == static_cast<int>(CanvasFlipModule::PivotMode::WindowCenter)) {
        g_origOnWholeCanvasTransformed(docByVal);
        return;
    }

    int editMode = -1;
    bool applyBrushPin = false;
    POINT cursorScreen{0, 0};
    if (g_pivotMode.load(std::memory_order_acquire) == static_cast<int>(CanvasFlipModule::PivotMode::BrushCursor)) {
        const auto containerKey = reinterpret_cast<uintptr_t>(docByVal->object);
        bool hasCursor = false;
        int32_t sx = 0, sy = 0;
        std::lock_guard<std::mutex> lock(g_editFlipMutex);
        if (g_pendingEditFlip.TryConsumeForContainer(containerKey, GetTickCount64(), editMode, hasCursor, sx, sy) &&
            hasCursor) {
            applyBrushPin = true;
            cursorScreen.x = sx;
            cursorScreen.y = sy;
        }
    }

    CanvasFlip::WholeCanvasSnapshot snap{};
    SnapshotDocumentViewsSeh(g_hostBase, docByVal, &snap, applyBrushPin, editMode, cursorScreen);
    if (!snap.active) {
        g_origOnWholeCanvasTransformed(docByVal);
        return;
    }

    ClearFlipCache();
    WholeCanvasFlipScope scope(snap);
    g_origOnWholeCanvasTransformed(docByVal);

    if (CspVerboseDiagnostics()) {
        const auto off = CanvasFlip::UnpackScrollOffset(snap.views[0].savedPackedOffset);
        size_t brushPinCount = 0;
        for (size_t i = 0; i < snap.count; ++i) {
            if (snap.views[i].hasBrushPin) ++brushPinCount;
        }
        char line[256];
        sprintf_s(
            line,
            "CanvasFlip WholeCanvas: views=%zu editMode=%d brushPins=%zu mainScroll=(%d,%d) targetCanvas=(%.1f,%.1f) targetWin=(%.1f,%.1f)",
            snap.count,
            editMode,
            brushPinCount,
            off.x,
            off.y,
            snap.views[0].targetCanvasPt.x,
            snap.views[0].targetCanvasPt.y,
            snap.views[0].targetWinPt.x,
            snap.views[0].targetWinPt.y);
        CspIdleLog(line);
    }
}

void HookApplyViewInfo(void* pwViewObj) {
    TouchTrackedPwView(pwViewObj);
    {
        ApplyViewInfoScope applyScope(pwViewObj);
        g_origApplyViewInfo(pwViewObj);
    }

    if (!nativeCallbacksActive.load(std::memory_order_acquire) ||
        !g_enabled.load(std::memory_order_acquire) ||
        g_pivotMode.load(std::memory_order_acquire) == static_cast<int>(CanvasFlipModule::PivotMode::WindowCenter) ||
        !g_hostBase ||
        !pwViewObj) {
        return;
    }

    const auto viewKey = reinterpret_cast<uintptr_t>(pwViewObj);
    if (g_wholeCanvasCtx.active) {
        if (const auto* snap = g_wholeCanvasCtx.Find(viewKey)) {
            // Re-stamp pre-flip scrollOffset right after ApplyViewInfo rebuilds
            // the canvasView transform (guarantees 0px shift even on Rotate 90
            // when W/H swap, and before UpdateScrollBars + render-matrix update).
            RestoreRawViewScrollSeh(g_hostBase, pwViewObj, snap->savedPackedOffset);
            if (snap->hasBrushPin) {
                AdjustRawViewScrollToPinSeh(
                    g_hostBase, pwViewObj, snap->targetCanvasPt, snap->targetWinPt, snap->dpiScale);
            }
        }
        return;
    }

    if (g_viewFlipCtx.pinToTarget && g_viewFlipCtx.inPlaceViewKey == viewKey) {
        ClearPendingPostApply();
        AdjustRawViewScrollToPinSeh(
            g_hostBase, pwViewObj, g_viewFlipCtx.pinCanvasPt, g_viewFlipCtx.pinTargetWin, g_viewFlipCtx.pinDpiScale);
        return;
    }

    if (g_viewFlipCtx.preserveScroll && g_viewFlipCtx.inPlaceViewKey == viewKey) {
        ClearPendingPostApply();
        RestoreRawViewScrollSeh(g_hostBase, pwViewObj, g_viewFlipCtx.inPlaceSavedOffset);
        return;
    }

    // Handle CSP 5.1.5's deferred ApplyViewInfo (dispatched by 0x2a70010 right after
    // SetReverseHorz/Vert returns) so stale ViewInfo+0x40 never snaps to center and
    // SmartCenter / BrushCursor pinning stays exact.
    CanvasFlip::PendingViewFlipPostApply post{};
    bool hasPost = false;
    {
        std::lock_guard<std::mutex> lock(g_postApplyMutex);
        hasPost = g_pendingPostApply.TryConsume(viewKey, GetTickCount64(), post);
    }
    if (hasPost) {
        if (post.pinToTarget) {
            AdjustRawViewScrollToPinSeh(
                g_hostBase, pwViewObj, post.pinCanvasPt, post.pinTargetWin, post.pinDpiScale);
        } else if (post.preserveScroll) {
            RestoreRawViewScrollSeh(g_hostBase, pwViewObj, post.savedOffset);
        }
    }
}

bool CheckAuxiliaryGuards(unsigned char* base) noexcept {
    struct Guard { uintptr_t rva; const unsigned char* bytes; size_t len; const char* name; };
    const Guard guards[] = {
        {RVA_PWVIEW_GET_RECT, GUARD_PWVIEW_GET_RECT, sizeof(GUARD_PWVIEW_GET_RECT), "PWView::GetRect"},
        {RVA_GET_CANVAS_OBJ, GUARD_GET_CANVAS_OBJ, sizeof(GUARD_GET_CANVAS_OBJ), "GetCanvasObj"},
        {RVA_GET_CANVAS_WIDTH, GUARD_GET_CANVAS_WIDTH, sizeof(GUARD_GET_CANVAS_WIDTH), "GetCanvasWidth"},
        {RVA_GET_CANVAS_HEIGHT, GUARD_GET_CANVAS_HEIGHT, sizeof(GUARD_GET_CANVAS_HEIGHT), "GetCanvasHeight"},
        {RVA_CANVAS_POS_TO_WINDOW_POS, GUARD_CANVAS_POS_TO_WINDOW_POS, sizeof(GUARD_CANVAS_POS_TO_WINDOW_POS), "CanvasPosToWindowPos"},
        {RVA_DOC_GET_VIEW_CONTAINER, GUARD_DOC_GET_VIEW_CONTAINER, sizeof(GUARD_DOC_GET_VIEW_CONTAINER), "DocGetViewContainer"},
        {RVA_VIEW_LOOKUP_BY_PROP, GUARD_VIEW_LOOKUP_BY_PROP, sizeof(GUARD_VIEW_LOOKUP_BY_PROP), "ViewLookupByProp"},
        {RVA_VIEW_GET_CANVAS_VIEW, GUARD_VIEW_GET_CANVAS_VIEW, sizeof(GUARD_VIEW_GET_CANVAS_VIEW), "ViewGetCanvasView"},
        {RVA_GET_PROP_ID, GUARD_GET_PROP_ID, sizeof(GUARD_GET_PROP_ID), "GetPropId"},
        {RVA_SET_INT_PROP, GUARD_SET_INT_PROP, sizeof(GUARD_SET_INT_PROP), "SetIntProp"},
        {RVA_PWVIEW_TO_SHARED, GUARD_PWVIEW_TO_SHARED, sizeof(GUARD_PWVIEW_TO_SHARED), "PwViewToShared"},
        {RVA_SET_SCROLL_OFFSET, GUARD_SET_SCROLL_OFFSET, sizeof(GUARD_SET_SCROLL_OFFSET), "SetScrollOffset"},
        {RVA_WINDOW_POS_TO_CANVAS_POS, GUARD_WINDOW_POS_TO_CANVAS_POS, sizeof(GUARD_WINDOW_POS_TO_CANVAS_POS), "WindowPosToCanvasPos"},
        {RVA_VIEW_CONVERT_RECT_TO_SCREEN, GUARD_VIEW_CONVERT_RECT_TO_SCREEN, sizeof(GUARD_VIEW_CONVERT_RECT_TO_SCREEN), "ViewConvertRectToScreen"},
        {RVA_VIEW_CONVERT_PT_FROM_SCREEN, GUARD_VIEW_CONVERT_PT_FROM_SCREEN, sizeof(GUARD_VIEW_CONVERT_PT_FROM_SCREEN), "ViewConvertPtFromScreen"},
        {RVA_VIEW_GET_WINDOW, GUARD_VIEW_GET_WINDOW, sizeof(GUARD_VIEW_GET_WINDOW), "ViewGetWindow"},
        {RVA_VIEW_GET_DPI_SCALE, GUARD_VIEW_GET_DPI_SCALE, sizeof(GUARD_VIEW_GET_DPI_SCALE), "ViewGetDpiScale"},
    };
    for (const auto& g : guards) {
        if (!NativeBytesMatch(base + g.rva, g.bytes, g.len)) {
            char line[180];
            sprintf_s(line, "CanvasFlip guard mismatch at %s (RVA 0x%llx); optimization skipped.",
                      g.name, static_cast<unsigned long long>(g.rva));
            CspIdleLog(line);
            return false;
        }
    }
    return true;
}

CspProfileV2::CanvasFlipBinding MakeLegacy515Binding() noexcept {
    CspProfileV2::CanvasFlipBinding b{};
    b.present = true;
    b.rvaSetReverseHorz           = static_cast<uint32_t>(RVA_SET_REVERSE_HORZ);
    b.rvaSetReverseVert           = static_cast<uint32_t>(RVA_SET_REVERSE_VERT);
    b.rvaGetViewportCenterCanvas  = static_cast<uint32_t>(RVA_GET_VIEWPORT_CENTER_CANVAS);
    b.rvaOnWholeCanvasTransformed = static_cast<uint32_t>(RVA_ON_WHOLE_CANVAS_TRANSFORMED);
    b.rvaApplyViewInfo            = static_cast<uint32_t>(RVA_APPLY_VIEW_INFO);
    b.rvaPreTranslateKeyMsg       = static_cast<uint32_t>(RVA_PRE_TRANSLATE_KEY_MSG);
    b.rvaCanvasViewSetTransform   = static_cast<uint32_t>(RVA_CANVAS_VIEW_SET_TRANSFORM);
    b.rvaCanvasViewDtor           = static_cast<uint32_t>(RVA_CANVAS_VIEW_DTOR);
    b.rvaMipmapInvalidateRect     = static_cast<uint32_t>(RVA_MIPMAP_INVALIDATE_RECT);
    b.rvaCacheEnsureRect          = static_cast<uint32_t>(RVA_CACHE_ENSURE_RECT);
    b.rvaPwViewGetRect            = static_cast<uint32_t>(RVA_PWVIEW_GET_RECT);
    b.rvaGetCanvasObj             = static_cast<uint32_t>(RVA_GET_CANVAS_OBJ);
    b.rvaGetCanvasWidth           = static_cast<uint32_t>(RVA_GET_CANVAS_WIDTH);
    b.rvaGetCanvasHeight          = static_cast<uint32_t>(RVA_GET_CANVAS_HEIGHT);
    b.rvaCanvasPosToWindowPos     = static_cast<uint32_t>(RVA_CANVAS_POS_TO_WINDOW_POS);
    b.rvaDocGetViewContainer      = static_cast<uint32_t>(RVA_DOC_GET_VIEW_CONTAINER);
    b.rvaViewLookupByProp         = static_cast<uint32_t>(RVA_VIEW_LOOKUP_BY_PROP);
    b.rvaViewGetCanvasView        = static_cast<uint32_t>(RVA_VIEW_GET_CANVAS_VIEW);
    b.rvaGetPropId                = static_cast<uint32_t>(RVA_GET_PROP_ID);
    b.rvaSetIntProp               = static_cast<uint32_t>(RVA_SET_INT_PROP);
    b.rvaPwViewToShared           = static_cast<uint32_t>(RVA_PWVIEW_TO_SHARED);
    b.rvaSetScrollOffset          = static_cast<uint32_t>(RVA_SET_SCROLL_OFFSET);
    b.rvaWindowPosToCanvasPos     = static_cast<uint32_t>(RVA_WINDOW_POS_TO_CANVAS_POS);
    b.rvaViewConvertRectToScreen  = static_cast<uint32_t>(RVA_VIEW_CONVERT_RECT_TO_SCREEN);
    b.rvaViewConvertPtFromScreen  = static_cast<uint32_t>(RVA_VIEW_CONVERT_PT_FROM_SCREEN);
    b.rvaViewGetWindow            = static_cast<uint32_t>(RVA_VIEW_GET_WINDOW);
    b.rvaViewGetDpiScale          = static_cast<uint32_t>(RVA_VIEW_GET_DPI_SCALE);
    b.rvaPropMainView             = static_cast<uint32_t>(RVA_PROP_MAIN_VIEW);
    b.rvaPropSecView              = static_cast<uint32_t>(RVA_PROP_SEC_VIEW);
    b.rvaPropResetScroll          = static_cast<uint32_t>(RVA_PROP_RESET_SCROLL);
    b.offCanvasViewScroll         = static_cast<uint16_t>(OFFSET_CANVAS_VIEW_SCROLL);
    b.offCanvasViewDisplayOpt     = static_cast<uint16_t>(OFFSET_CANVAS_VIEW_DISPLAY_OPT);
    return b;
}

inline const char* PivotModeName(int modeInt) noexcept {
    switch (static_cast<CanvasFlipModule::PivotMode>(modeInt)) {
    case CanvasFlipModule::PivotMode::BrushCursor:  return "brush-cursor";
    case CanvasFlipModule::PivotMode::WindowCenter: return "window-center";
    default:                                        return "smart-center";
    }
}

inline CanvasFlipModule::PivotMode SanitizeModulePivotMode(int raw) noexcept {
    if (raw == static_cast<int>(CanvasFlipModule::PivotMode::BrushCursor)) {
        return CanvasFlipModule::PivotMode::BrushCursor;
    }
    if (raw == static_cast<int>(CanvasFlipModule::PivotMode::WindowCenter)) {
        return CanvasFlipModule::PivotMode::WindowCenter;
    }
    return CanvasFlipModule::PivotMode::SmartCenter;
}

} // namespace

namespace CanvasFlipModule {

void Prepare(const wchar_t* ini, bool supported) noexcept {
    g_supportedHost.store(supported, std::memory_order_release);
    // Default ON (1) when key is absent so smart in-place flip works out of the box.
    const bool pref = (!ini || !ini[0]) ? true : (GetPrivateProfileIntW(L"CanvasFlip", L"Enabled", 1, ini) != 0);
    PivotMode loadedMode = PivotMode::SmartCenter;
    if (ini && ini[0]) {
        const int explicitMode = static_cast<int>(GetPrivateProfileIntW(L"CanvasFlip", L"PivotMode", -1, ini));
        if (explicitMode >= 0 && explicitMode <= static_cast<int>(PivotMode::WindowCenter)) {
            loadedMode = SanitizeModulePivotMode(explicitMode);
        } else {
            const bool brushCenter = GetPrivateProfileIntW(L"CanvasFlip", L"FlipAroundBrush", 0, ini) != 0;
            loadedMode = brushCenter ? PivotMode::BrushCursor : PivotMode::SmartCenter;
        }
    }
    const int modeInt = static_cast<int>(loadedMode);
    const uint32_t holdMs = ReadHoldIntervalFromIni(ini);
    g_requested.store(pref, std::memory_order_release);
    g_enabled.store(supported && pref, std::memory_order_release);
    g_requestedPivotMode.store(modeInt, std::memory_order_release);
    g_pivotMode.store(modeInt, std::memory_order_release);
    g_requestedHoldIntervalMs.store(holdMs, std::memory_order_release);
    g_holdIntervalMs.store(holdMs, std::memory_order_release);
    ClearFlipCache();
    ClearPendingPostApply();
    ResetHoldThrottle();
    ClearPendingEditFlip();
}

bool InitializeHooks(void* base, const CspProfileV2::CanvasFlipBinding* binding) noexcept {
    using namespace CspProfileV2;
    if (!base) {
        g_hooksInstalled.store(false, std::memory_order_release);
        return false;
    }
    if (g_hooksInstalled.load(std::memory_order_acquire)) {
        return true;
    }
    auto* host = static_cast<unsigned char*>(base);

    if (binding && binding->present) {
        const auto baseAddr = reinterpret_cast<uintptr_t>(host);
        uint8_t act[10][32]{};
        const GuardSpec* hGuards[10] = {
            &binding->guardGetViewportCenterCanvas,
            &binding->guardApplyViewInfo,
            &binding->guardSetReverseHorz,
            &binding->guardSetReverseVert,
            &binding->guardOnWholeCanvasTransformed,
            &binding->guardPreTranslateKeyMsg,
            &binding->guardCanvasViewSetTransform,
            &binding->guardCanvasViewDtor,
            &binding->guardMipmapInvalidateRect,
            &binding->guardCacheEnsureRect,
        };
        for (size_t i = 0; i < 10; ++i) {
            if (VerifyGuardAndRead(baseAddr, *hGuards[i], DefaultProcessMemReader, act[i]) != ModuleStatus::Ready) {
                char line[192];
                sprintf_s(line, "CanvasFlip: Profile v2 hook guard[%zu] mismatch at RVA 0x%x; skipped.",
                          i, hGuards[i]->rva);
                CspIdleLog(line);
                return false;
            }
        }
        if (VerifyGuards(baseAddr, binding->helperGuards, DefaultProcessMemReader) != ModuleStatus::Ready ||
            VerifyGuards(baseAddr, binding->dataRefGuards, DefaultProcessMemReader) != ModuleStatus::Ready) {
            CspIdleLog("CanvasFlip: Profile v2 helper/DataRef guard mismatch; skipped.");
            return false;
        }
        {
            std::lock_guard<std::recursive_mutex> lock(nativeHookMutex);
            if (nativeHookCount + 10 > _countof(nativeHooks)) {
                CspIdleLog("CanvasFlip hook table capacity insufficient; optimization skipped.");
                return false;
            }
        }
        g_binding = *binding;
        g_hostBase = host;

        const bool okEnsure =
            InstallNativeHook(host + g_binding.rvaGetViewportCenterCanvas,
                              reinterpret_cast<void*>(HookGetViewportCenterInCanvasCoords),
                              act[0], hGuards[0]->len, &g_origGetViewportCenter) != nullptr &&
            InstallNativeHook(host + g_binding.rvaApplyViewInfo,
                              reinterpret_cast<void*>(HookApplyViewInfo),
                              act[1], hGuards[1]->len, &g_origApplyViewInfo) != nullptr &&
            InstallNativeHook(host + g_binding.rvaSetReverseHorz,
                              reinterpret_cast<void*>(HookSetReverseHorz),
                              act[2], hGuards[2]->len, &g_origSetReverseHorz) != nullptr &&
            InstallNativeHook(host + g_binding.rvaSetReverseVert,
                              reinterpret_cast<void*>(HookSetReverseVert),
                              act[3], hGuards[3]->len, &g_origSetReverseVert) != nullptr &&
            InstallNativeHook(host + g_binding.rvaOnWholeCanvasTransformed,
                              reinterpret_cast<void*>(HookOnWholeCanvasTransformed),
                              act[4], hGuards[4]->len, &g_origOnWholeCanvasTransformed) != nullptr &&
            InstallNativeHook(host + g_binding.rvaPreTranslateKeyMsg,
                              reinterpret_cast<void*>(HookPreTranslateKeyMsg),
                              act[5], hGuards[5]->len, &g_origPreTranslateKeyMsg) != nullptr &&
            InstallNativeHook(host + g_binding.rvaCanvasViewSetTransform,
                              reinterpret_cast<void*>(HookCanvasViewSetTransform),
                              act[6], hGuards[6]->len, &g_origCanvasViewSetTransform) != nullptr &&
            InstallNativeHook(host + g_binding.rvaCanvasViewDtor,
                              reinterpret_cast<void*>(HookCanvasViewDtor),
                              act[7], hGuards[7]->len, &g_origCanvasViewDtor) != nullptr &&
            InstallNativeHook(host + g_binding.rvaMipmapInvalidateRect,
                              reinterpret_cast<void*>(HookMipmapInvalidateRect),
                              act[8], hGuards[8]->len, &g_origMipmapInvalidateRect) != nullptr &&
            InstallNativeHook(host + g_binding.rvaCacheEnsureRect,
                              reinterpret_cast<void*>(HookCacheEnsureRect),
                              act[9], hGuards[9]->len, &g_origCacheEnsureRect) != nullptr;
        if (!okEnsure) {
            CspIdleLog("CanvasFlip failed to install all 10 native hooks via Profile v2; optimization inactive.");
            return false;
        }
        g_hooksInstalled.store(true, std::memory_order_release);
        g_supportedHost.store(true, std::memory_order_release);
        g_enabled.store(g_requested.load(std::memory_order_acquire), std::memory_order_release);
        g_pivotMode.store(g_requestedPivotMode.load(std::memory_order_acquire), std::memory_order_release);
        g_holdIntervalMs.store(g_requestedHoldIntervalMs.load(std::memory_order_acquire), std::memory_order_release);
        char line[300];
        sprintf_s(line, "CanvasFlip installed via Profile v2 (10 hooks + %zu helper + %zu DataRef guards, smartFlip=%d, pivotMode=%s, holdInterval=%ums).",
                  binding->helperGuards.size(), binding->dataRefGuards.size(),
                  g_enabled.load(std::memory_order_acquire) ? 1 : 0,
                  PivotModeName(g_pivotMode.load(std::memory_order_acquire)),
                  static_cast<unsigned>(g_holdIntervalMs.load(std::memory_order_acquire)));
        CspIdleLog(line);
        return true;
    }

    if (!CspHost::IsCsp515()) {
        g_hooksInstalled.store(false, std::memory_order_release);
        return false;
    }
    if (!CheckAuxiliaryGuards(host)) {
        return false;
    }
    if (!NativeBytesMatch(host + RVA_SET_REVERSE_HORZ, GUARD_SET_REVERSE_HORZ, sizeof(GUARD_SET_REVERSE_HORZ)) ||
        !NativeBytesMatch(host + RVA_SET_REVERSE_VERT, GUARD_SET_REVERSE_VERT, sizeof(GUARD_SET_REVERSE_VERT)) ||
        !NativeBytesMatch(host + RVA_GET_VIEWPORT_CENTER_CANVAS, GUARD_GET_VIEWPORT_CENTER_CANVAS, sizeof(GUARD_GET_VIEWPORT_CENTER_CANVAS)) ||
        !NativeBytesMatch(host + RVA_ON_WHOLE_CANVAS_TRANSFORMED, GUARD_ON_WHOLE_CANVAS_TRANSFORMED, sizeof(GUARD_ON_WHOLE_CANVAS_TRANSFORMED)) ||
        !NativeBytesMatch(host + RVA_APPLY_VIEW_INFO, GUARD_APPLY_VIEW_INFO, sizeof(GUARD_APPLY_VIEW_INFO)) ||
        !NativeBytesMatch(host + RVA_PRE_TRANSLATE_KEY_MSG, GUARD_PRE_TRANSLATE_KEY_MSG, sizeof(GUARD_PRE_TRANSLATE_KEY_MSG)) ||
        !NativeBytesMatch(host + RVA_CANVAS_VIEW_SET_TRANSFORM, GUARD_CANVAS_VIEW_SET_TRANSFORM, sizeof(GUARD_CANVAS_VIEW_SET_TRANSFORM)) ||
        !NativeBytesMatch(host + RVA_CANVAS_VIEW_DTOR, GUARD_CANVAS_VIEW_DTOR, sizeof(GUARD_CANVAS_VIEW_DTOR)) ||
        !NativeBytesMatch(host + RVA_MIPMAP_INVALIDATE_RECT, GUARD_MIPMAP_INVALIDATE_RECT, sizeof(GUARD_MIPMAP_INVALIDATE_RECT)) ||
        !NativeBytesMatch(host + RVA_CACHE_ENSURE_RECT, GUARD_CACHE_ENSURE_RECT, sizeof(GUARD_CACHE_ENSURE_RECT))) {
        CspIdleLog("CanvasFlip hook prologue mismatch; optimization skipped.");
        return false;
    }
    {
        std::lock_guard<std::recursive_mutex> lock(nativeHookMutex);
        if (nativeHookCount + 10 > _countof(nativeHooks)) {
            CspIdleLog("CanvasFlip hook table capacity insufficient; optimization skipped.");
            return false;
        }
    }

    g_binding = MakeLegacy515Binding();
    g_hostBase = host;
    const bool okCenter = InstallNativeHook(
        host + RVA_GET_VIEWPORT_CENTER_CANVAS,
        reinterpret_cast<void*>(HookGetViewportCenterInCanvasCoords),
        GUARD_GET_VIEWPORT_CENTER_CANVAS,
        sizeof(GUARD_GET_VIEWPORT_CENTER_CANVAS),
        &g_origGetViewportCenter) != nullptr;
    const bool okApply = okCenter && InstallNativeHook(
        host + RVA_APPLY_VIEW_INFO,
        reinterpret_cast<void*>(HookApplyViewInfo),
        GUARD_APPLY_VIEW_INFO,
        sizeof(GUARD_APPLY_VIEW_INFO),
        &g_origApplyViewInfo) != nullptr;
    const bool okHorz = okApply && InstallNativeHook(
        host + RVA_SET_REVERSE_HORZ,
        reinterpret_cast<void*>(HookSetReverseHorz),
        GUARD_SET_REVERSE_HORZ,
        sizeof(GUARD_SET_REVERSE_HORZ),
        &g_origSetReverseHorz) != nullptr;
    const bool okVert = okHorz && InstallNativeHook(
        host + RVA_SET_REVERSE_VERT,
        reinterpret_cast<void*>(HookSetReverseVert),
        GUARD_SET_REVERSE_VERT,
        sizeof(GUARD_SET_REVERSE_VERT),
        &g_origSetReverseVert) != nullptr;
    const bool okWhole = okVert && InstallNativeHook(
        host + RVA_ON_WHOLE_CANVAS_TRANSFORMED,
        reinterpret_cast<void*>(HookOnWholeCanvasTransformed),
        GUARD_ON_WHOLE_CANVAS_TRANSFORMED,
        sizeof(GUARD_ON_WHOLE_CANVAS_TRANSFORMED),
        &g_origOnWholeCanvasTransformed) != nullptr;
    const bool okKey = okWhole && InstallNativeHook(
        host + RVA_PRE_TRANSLATE_KEY_MSG,
        reinterpret_cast<void*>(HookPreTranslateKeyMsg),
        GUARD_PRE_TRANSLATE_KEY_MSG,
        sizeof(GUARD_PRE_TRANSLATE_KEY_MSG),
        &g_origPreTranslateKeyMsg) != nullptr;
    const bool okSetTransform = okKey && InstallNativeHook(
        host + RVA_CANVAS_VIEW_SET_TRANSFORM,
        reinterpret_cast<void*>(HookCanvasViewSetTransform),
        GUARD_CANVAS_VIEW_SET_TRANSFORM,
        sizeof(GUARD_CANVAS_VIEW_SET_TRANSFORM),
        &g_origCanvasViewSetTransform) != nullptr;
    const bool okDtor = okSetTransform && InstallNativeHook(
        host + RVA_CANVAS_VIEW_DTOR,
        reinterpret_cast<void*>(HookCanvasViewDtor),
        GUARD_CANVAS_VIEW_DTOR,
        sizeof(GUARD_CANVAS_VIEW_DTOR),
        &g_origCanvasViewDtor) != nullptr;
    const bool okMipmap = okDtor && InstallNativeHook(
        host + RVA_MIPMAP_INVALIDATE_RECT,
        reinterpret_cast<void*>(HookMipmapInvalidateRect),
        GUARD_MIPMAP_INVALIDATE_RECT,
        sizeof(GUARD_MIPMAP_INVALIDATE_RECT),
        &g_origMipmapInvalidateRect) != nullptr;
    const bool okEnsure = okMipmap && InstallNativeHook(
        host + RVA_CACHE_ENSURE_RECT,
        reinterpret_cast<void*>(HookCacheEnsureRect),
        GUARD_CACHE_ENSURE_RECT,
        sizeof(GUARD_CACHE_ENSURE_RECT),
        &g_origCacheEnsureRect) != nullptr;

    if (!okEnsure) {
        CspIdleLog("CanvasFlip failed to install all 10 native hooks; optimization inactive.");
        return false;
    }
    g_hooksInstalled.store(true, std::memory_order_release);
    g_supportedHost.store(true, std::memory_order_release);
    g_enabled.store(g_requested.load(std::memory_order_acquire), std::memory_order_release);
    g_pivotMode.store(g_requestedPivotMode.load(std::memory_order_acquire), std::memory_order_release);
    g_holdIntervalMs.store(g_requestedHoldIntervalMs.load(std::memory_order_acquire), std::memory_order_release);
    char line[280];
    sprintf_s(line, "CanvasFlip installed on CSP 5.1.5 (10 hooks + 17 helper guards, smartFlip=%d, pivotMode=%s, flipCacheAndThrottle=always-on, holdInterval=%ums).",
              g_enabled.load(std::memory_order_acquire) ? 1 : 0,
              PivotModeName(g_pivotMode.load(std::memory_order_acquire)),
              static_cast<unsigned>(g_holdIntervalMs.load(std::memory_order_acquire)));
    CspIdleLog(line);
    return true;
}

bool InitializeHooks(void* base) noexcept {
    return InitializeHooks(base, nullptr);
}

bool Available() noexcept {
    return g_supportedHost.load(std::memory_order_acquire) &&
           g_hooksInstalled.load(std::memory_order_acquire);
}

bool Requested() noexcept {
    return g_requested.load(std::memory_order_acquire);
}

bool Active() noexcept {
    return Available() && g_enabled.load(std::memory_order_acquire);
}

PivotMode GetPivotMode() noexcept {
    return static_cast<PivotMode>(g_requestedPivotMode.load(std::memory_order_acquire));
}

uint32_t GetHoldIntervalMs() noexcept {
    return g_requestedHoldIntervalMs.load(std::memory_order_acquire);
}

Settings GetSettings() noexcept {
    return Settings{Requested(), GetPivotMode(), GetHoldIntervalMs()};
}

bool SetEnabled(bool enabled) noexcept {
    if (!Available()) {
        return !enabled;
    }
    const bool prevEnabled = g_enabled.exchange(enabled, std::memory_order_acq_rel);
    g_pendingViewFlipAxis.store(static_cast<int>(CanvasFlip::Axis::None), std::memory_order_release);
    ClearFlipCache();
    ClearPendingPostApply();
    uint64_t hits = 0, misses = 0, stores = 0, recycles = 0, dirtyInv = 0, nonFlips = 0;
    {
        std::lock_guard<std::mutex> lock(g_surfaceCacheMutex);
        hits = g_surfaceCache.hits;
        misses = g_surfaceCache.misses;
        stores = g_surfaceCache.stores;
        recycles = g_surfaceCache.recycles;
        dirtyInv = g_surfaceCache.dirtyInvalidations;
        nonFlips = g_surfaceCache.nonFlipTransforms;
    }
    const DWORD uiTid = g_uiThreadId.load(std::memory_order_acquire);
    const bool onUiThread = (uiTid == 0 || uiTid == GetCurrentThreadId());
    ClearSurfaceCache(onUiThread);
    ResetHoldThrottle();
    ClearPendingEditFlip();
    if (prevEnabled != enabled) {
        char line[416];
        sprintf_s(line,
                  "CanvasFlip toggled: smartPivot=%d (revH=%llu revV=%llu whole=%llu applySt=%llu otherSt=%llu hits=%llu misses=%llu stores=%llu recycles=%llu dirtyInv=%llu nonFlip=%llu keyEv=%llu keyDrops=%llu asyncDrops=%llu)",
                  enabled ? 1 : 0,
                  static_cast<unsigned long long>(g_setRevHorzCalls.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(g_setRevVertCalls.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(g_wholeCanvasCalls.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(g_applySetTransformCalls.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(g_otherSetTransformCalls.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(hits),
                  static_cast<unsigned long long>(misses),
                  static_cast<unsigned long long>(stores),
                  static_cast<unsigned long long>(recycles),
                  static_cast<unsigned long long>(dirtyInv),
                  static_cast<unsigned long long>(nonFlips),
                  static_cast<unsigned long long>(g_keyDownEvents.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(g_keyCallbackSuppressedCount.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(g_asyncSuppressedCount.load(std::memory_order_relaxed)));
        CspIdleLog(line);
    }
    return true;
}

bool SetPivotMode(PivotMode mode) noexcept {
    const PivotMode safeMode = SanitizeModulePivotMode(static_cast<int>(mode));
    if (!Available()) {
        return safeMode == PivotMode::SmartCenter;
    }
    ClearFlipCache();
    ClearPendingPostApply();
    ClearPendingEditFlip();
    g_pivotMode.store(static_cast<int>(safeMode), std::memory_order_release);
    char line[128];
    sprintf_s(line, "CanvasFlip pivot mode toggled: %s", PivotModeName(static_cast<int>(safeMode)));
    CspIdleLog(line);
    return true;
}

bool SetHoldIntervalMs(uint32_t intervalMs) noexcept {
    if (!Available()) {
        return intervalMs == kDefaultHoldIntervalMs;
    }
    const uint32_t clamped = ClampHoldIntervalMs(intervalMs);
    g_holdIntervalMs.store(clamped, std::memory_order_release);
    ResetHoldThrottle();
    char line[128];
    sprintf_s(line, "CanvasFlip hold interval updated: %u ms", static_cast<unsigned>(clamped));
    CspIdleLog(line);
    return true;
}

void CommitPreference(bool enabled) noexcept {
    g_requested.store(enabled, std::memory_order_release);
}

void CommitPivotMode(PivotMode mode) noexcept {
    g_requestedPivotMode.store(static_cast<int>(SanitizeModulePivotMode(static_cast<int>(mode))), std::memory_order_release);
}

void CommitHoldIntervalMs(uint32_t intervalMs) noexcept {
    g_requestedHoldIntervalMs.store(ClampHoldIntervalMs(intervalMs), std::memory_order_release);
}

void BeginEditRotateFlip(int mode) noexcept {
    if (!nativeCallbacksActive.load(std::memory_order_acquire) ||
        !g_enabled.load(std::memory_order_acquire)) {
        return;
    }
    if (g_pivotMode.load(std::memory_order_acquire) != static_cast<int>(PivotMode::BrushCursor)) {
        std::lock_guard<std::mutex> lock(g_editFlipMutex);
        g_pendingEditFlip.Begin(-1, false, 0, 0);
        return;
    }
    POINT cursorScreen{0, 0};
    const bool hasCursor = GetCursorPos(&cursorScreen) != FALSE;
    std::lock_guard<std::mutex> lock(g_editFlipMutex);
    g_pendingEditFlip.Begin(mode, hasCursor, cursorScreen.x, cursorScreen.y);
}

void EndEditRotateFlip(bool succeeded) noexcept {
    if (!nativeCallbacksActive.load(std::memory_order_acquire) ||
        !g_enabled.load(std::memory_order_acquire)) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_editFlipMutex);
    g_pendingEditFlip.End(succeeded, GetTickCount64());
}

void CancelPendingEditRotateFlip() noexcept {
    if (!nativeCallbacksActive.load(std::memory_order_acquire) ||
        !g_enabled.load(std::memory_order_acquire)) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_editFlipMutex);
    g_pendingEditFlip.Cancel();
}

bool ProbeCanvasTransformAtScreenPointSeh(
    unsigned char* base,
    void* pwViewObj,
    int32_t screenX,
    int32_t screenY,
    double fallbackScale,
    double rotateDeg,
    int flipH,
    int flipV,
    CanvasFlipModule::CanvasTransformInfo* out) noexcept
{
    if (!base || !pwViewObj || !out) return false;
    if (!NativeReadable(pwViewObj, 0x20)) return false;
    if (!NavigatorPreviewModule::QueryViewVisible(pwViewObj)) return false;

    bool ok = false;
    NativeShared viewSp{nullptr, nullptr};
    NativeShared rootViewSp{nullptr, nullptr};
    NativeShared canvasSp{nullptr, nullptr};
    __try {
        auto getRect = reinterpret_cast<PwViewGetRectFn>(base + g_binding.rvaPwViewGetRect);
        auto convertRectToScreen = reinterpret_cast<ViewConvertRectToScreenFn>(base + g_binding.rvaViewConvertRectToScreen);
        auto getWindow = reinterpret_cast<ViewGetWindowFn>(base + g_binding.rvaViewGetWindow);
        auto toShared = reinterpret_cast<PwViewToSharedFn>(base + g_binding.rvaPwViewToShared);
        auto canvasToWin = reinterpret_cast<CanvasToWindowFn>(base + g_binding.rvaCanvasPosToWindowPos);
        auto getCanvas = reinterpret_cast<GetCanvasObjFn>(base + g_binding.rvaGetCanvasObj);

        CanvasFlip::RectI localRect{};
        getRect(pwViewObj, &localRect);
        if (localRect.right <= localRect.left || localRect.bottom <= localRect.top) {
            return false;
        }

        CanvasFlip::RectI screenRect{};
        if (!convertRectToScreen(pwViewObj, &screenRect, &localRect) ||
            screenRect.right <= screenRect.left || screenRect.bottom <= screenRect.top) {
            return false;
        }
        if (screenX < screenRect.left || screenX >= screenRect.right ||
            screenY < screenRect.top  || screenY >= screenRect.bottom) {
            return false;
        }

        // Occlusion guard: ignore if covered by another opaque top-level window/palette.
        getWindow(pwViewObj, &rootViewSp);
        if (rootViewSp.object) {
            void* pwWinObj = nullptr;
            void* pwWinCtrl = nullptr;
            LONG pwWinUses = 0;
            void* osWin = nullptr;
            HWND hostHwnd = nullptr;
            if (ReadPtrSafe(reinterpret_cast<uintptr_t>(rootViewSp.object) + 0x240, &pwWinObj, sizeof(pwWinObj)) && pwWinObj &&
                ReadPtrSafe(reinterpret_cast<uintptr_t>(rootViewSp.object) + 0x248, &pwWinCtrl, sizeof(pwWinCtrl)) && pwWinCtrl &&
                ReadPtrSafe(reinterpret_cast<uintptr_t>(pwWinCtrl) + 8, &pwWinUses, sizeof(pwWinUses)) && pwWinUses > 0 &&
                ReadPtrSafe(reinterpret_cast<uintptr_t>(pwWinObj) + g_binding.offPwWindowOsWin, &osWin, sizeof(osWin)) && osWin &&
                ReadPtrSafe(reinterpret_cast<uintptr_t>(osWin) + g_binding.offPwOsWindowHwnd, &hostHwnd, sizeof(hostHwnd)) && hostHwnd &&
                IsWindow(hostHwnd)) {
                const POINT pt{ screenX, screenY };
                HWND under = WindowFromPoint(pt);
                if (under) {
                    HWND underRoot = GetAncestor(under, GA_ROOT);
                    HWND hostRoot = GetAncestor(hostHwnd, GA_ROOT);
                    if (underRoot && hostRoot && underRoot != hostRoot) {
                        const LONG_PTR exStyle = GetWindowLongPtrW(underRoot, GWL_EXSTYLE);
                        if ((exStyle & WS_EX_TRANSPARENT) == 0) {
                            ReleaseNativeShared(rootViewSp);
                            return false;
                        }
                    }
                }
            }
        }
        ReleaseNativeShared(rootViewSp);

        const double sx = static_cast<double>(screenRect.right - screenRect.left) /
                          static_cast<double>(localRect.right - localRect.left);
        const double sy = static_cast<double>(screenRect.bottom - screenRect.top) /
                          static_cast<double>(localRect.bottom - localRect.top);
        const double viewDpiScale = (std::isfinite(sx) && sx > 0.0 && std::isfinite(sy) && sy > 0.0)
            ? (0.5 * (sx + sy)) : 1.0;

        double pxPerCanvas = (std::isfinite(fallbackScale) && fallbackScale > 0.0) ? fallbackScale : 1.0;
        double canvasDpi = 72.0;
        double axX = 1.0, axY = 0.0, ayX = 0.0, ayY = 1.0;

        toShared(pwViewObj, &viewSp);
        if (viewSp.object) {
            const CanvasFlip::Point2d c0{ 0.0, 0.0 };
            const CanvasFlip::Point2d cX{ 100.0, 0.0 };
            const CanvasFlip::Point2d cY{ 0.0, 100.0 };
            CanvasFlip::Point2d w0{}, wX{}, wY{};
            NativeShared v0 = RetainNative(viewSp);
            canvasToWin(&w0, &v0, &c0);
            NativeShared vX = RetainNative(viewSp);
            canvasToWin(&wX, &vX, &cX);
            NativeShared vY = RetainNative(viewSp);
            canvasToWin(&wY, &vY, &cY);

            if (CanvasFlip::IsFinitePoint(w0) && CanvasFlip::IsFinitePoint(wX) && CanvasFlip::IsFinitePoint(wY)) {
                const double vxX = (wX.x - w0.x) * sx;
                const double vxY = (wX.y - w0.y) * sy;
                const double vyX = (wY.x - w0.x) * sx;
                const double vyY = (wY.y - w0.y) * sy;
                const double lenX = std::hypot(vxX, vxY);
                const double lenY = std::hypot(vyX, vyY);
                if (lenX > 1e-4 && lenY > 1e-4) {
                    pxPerCanvas = 0.5 * (lenX + lenY) / 100.0;
                    axX = vxX / lenX;
                    axY = vxY / lenX;
                    ayX = vyX / lenY;
                    ayY = vyY / lenY;
                }
            }

            // Read document resolution DPI (verified `movsd xmm0, [rcx + 0xe8]` across CSP 5.1.0/5.1.5/5.2.0 & UDM 4.0.5)
            NativeShared vCan = RetainNative(viewSp);
            getCanvas(&canvasSp, &vCan);
            if (canvasSp.object) {
                double dpiVal = 0.0;
                if (ReadPtrSafe(reinterpret_cast<uintptr_t>(canvasSp.object) + 0xe8, &dpiVal, sizeof(dpiVal)) &&
                    std::isfinite(dpiVal) && dpiVal >= 1.0 && dpiVal <= 24000.0) {
                    canvasDpi = dpiVal;
                }
            }
            ReleaseNativeShared(canvasSp);
        }
        ReleaseNativeShared(viewSp);

        out->valid = true;
        out->screenPxPerCanvasPx = pxPerCanvas;
        out->viewDpiScale = viewDpiScale;
        out->canvasDpi = canvasDpi;
        out->axisXX = axX;
        out->axisXY = axY;
        out->axisYX = ayX;
        out->axisYY = ayY;
        out->rotateDeg = rotateDeg;
        out->flipH = (flipH != 0);
        out->flipV = (flipV != 0);
        out->viewportLeft = screenRect.left;
        out->viewportTop = screenRect.top;
        out->viewportRight = screenRect.right;
        out->viewportBottom = screenRect.bottom;
        ok = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReleaseNativeShared(canvasSp);
        ReleaseNativeShared(rootViewSp);
        ReleaseNativeShared(viewSp);
        ok = false;
    }
    return ok;
}

bool ConvertViewLocalPointToScreenSeh(
    unsigned char* base,
    void* pwViewObj,
    double localX,
    double localY,
    int32_t* outScreenX,
    int32_t* outScreenY,
    CanvasFlipModule::CanvasTransformInfo* outXform) noexcept
{
    if (!base || !pwViewObj || !outScreenX || !outScreenY) return false;
    if (!NativeReadable(pwViewObj, 0x20)) return false;

    bool ok = false;
    NativeShared viewSp{nullptr, nullptr};
    NativeShared canvasSp{nullptr, nullptr};
    __try {
        auto getRect = reinterpret_cast<PwViewGetRectFn>(base + g_binding.rvaPwViewGetRect);
        auto convertRectToScreen = reinterpret_cast<ViewConvertRectToScreenFn>(base + g_binding.rvaViewConvertRectToScreen);

        CanvasFlip::RectI localRect{};
        getRect(pwViewObj, &localRect);
        if (localRect.right <= localRect.left || localRect.bottom <= localRect.top) {
            return false;
        }
        CanvasFlip::RectI screenRect{};
        if (!convertRectToScreen(pwViewObj, &screenRect, &localRect) ||
            screenRect.right <= screenRect.left || screenRect.bottom <= screenRect.top) {
            return false;
        }

        const double sx = static_cast<double>(screenRect.right - screenRect.left) /
                          static_cast<double>(localRect.right - localRect.left);
        const double sy = static_cast<double>(screenRect.bottom - screenRect.top) /
                          static_cast<double>(localRect.bottom - localRect.top);
        const double rx = static_cast<double>(screenRect.left) + (localX - static_cast<double>(localRect.left)) * sx;
        const double ry = static_cast<double>(screenRect.top)  + (localY - static_cast<double>(localRect.top))  * sy;
        if (!std::isfinite(rx) || !std::isfinite(ry)) return false;
        *outScreenX = static_cast<int32_t>(std::lround(rx));
        *outScreenY = static_cast<int32_t>(std::lround(ry));

        if (outXform) {
            *outXform = CanvasFlipModule::CanvasTransformInfo{};
            outXform->viewDpiScale = (std::isfinite(sx) && sx > 0.0 && std::isfinite(sy) && sy > 0.0)
                ? (0.5 * (sx + sy)) : 1.0;
            outXform->viewportLeft = screenRect.left;
            outXform->viewportTop = screenRect.top;
            outXform->viewportRight = screenRect.right;
            outXform->viewportBottom = screenRect.bottom;

            auto toShared = reinterpret_cast<PwViewToSharedFn>(base + g_binding.rvaPwViewToShared);
            auto canvasToWin = reinterpret_cast<CanvasToWindowFn>(base + g_binding.rvaCanvasPosToWindowPos);
            auto getCanvas = reinterpret_cast<GetCanvasObjFn>(base + g_binding.rvaGetCanvasObj);
            toShared(pwViewObj, &viewSp);
            if (viewSp.object) {
                const CanvasFlip::Point2d c0{ 0.0, 0.0 };
                const CanvasFlip::Point2d cX{ 100.0, 0.0 };
                const CanvasFlip::Point2d cY{ 0.0, 100.0 };
                CanvasFlip::Point2d w0{}, wX{}, wY{};
                NativeShared v0 = RetainNative(viewSp);
                canvasToWin(&w0, &v0, &c0);
                NativeShared vX = RetainNative(viewSp);
                canvasToWin(&wX, &vX, &cX);
                NativeShared vY = RetainNative(viewSp);
                canvasToWin(&wY, &vY, &cY);
                if (CanvasFlip::IsFinitePoint(w0) && CanvasFlip::IsFinitePoint(wX) && CanvasFlip::IsFinitePoint(wY)) {
                    const double vxX = (wX.x - w0.x) * sx;
                    const double vxY = (wX.y - w0.y) * sy;
                    const double vyX = (wY.x - w0.x) * sx;
                    const double vyY = (wY.y - w0.y) * sy;
                    const double lenX = std::hypot(vxX, vxY);
                    const double lenY = std::hypot(vyX, vyY);
                    if (lenX > 1e-4 && lenY > 1e-4) {
                        outXform->screenPxPerCanvasPx = 0.5 * (lenX + lenY) / 100.0;
                        outXform->axisXX = vxX / lenX;
                        outXform->axisXY = vxY / lenX;
                        outXform->axisYX = vyX / lenY;
                        outXform->axisYY = vyY / lenY;
                    }
                }
                NativeShared vCan = RetainNative(viewSp);
                getCanvas(&canvasSp, &vCan);
                if (canvasSp.object) {
                    double dpiVal = 0.0;
                    if (ReadPtrSafe(reinterpret_cast<uintptr_t>(canvasSp.object) + 0xe8, &dpiVal, sizeof(dpiVal)) &&
                        std::isfinite(dpiVal) && dpiVal >= 1.0 && dpiVal <= 24000.0) {
                        outXform->canvasDpi = dpiVal;
                    }
                }
                ReleaseNativeShared(canvasSp);
            }
            ReleaseNativeShared(viewSp);
            outXform->valid = true;
            outXform->hasTrackedViews = true;
        }
        ok = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReleaseNativeShared(canvasSp);
        ReleaseNativeShared(viewSp);
        ok = false;
    }
    return ok;
}

bool AllowShortcutFlip() noexcept {
    return AllowShortcutFlipInternal(g_holdIntervalMs.load(std::memory_order_acquire));
}

bool ConvertViewLocalPointToScreen(
    void* pwViewObj,
    double localX,
    double localY,
    int32_t& outScreenX,
    int32_t& outScreenY,
    CanvasTransformInfo* outXform) noexcept
{
    if (!nativeCallbacksActive.load(std::memory_order_acquire) ||
        !g_hooksInstalled.load(std::memory_order_acquire) ||
        !g_hostBase || !pwViewObj) {
        return false;
    }
    const DWORD uiTid = g_uiThreadId.load(std::memory_order_acquire);
    if (uiTid != 0 && uiTid != GetCurrentThreadId()) {
        return false;
    }
    return ConvertViewLocalPointToScreenSeh(
        g_hostBase, pwViewObj, localX, localY, &outScreenX, &outScreenY, outXform);
}

bool QueryCanvasTransformAtScreenPoint(int32_t screenX, int32_t screenY, CanvasTransformInfo& out) noexcept {
    out = CanvasTransformInfo{};
    if (!nativeCallbacksActive.load(std::memory_order_acquire) ||
        !g_hooksInstalled.load(std::memory_order_acquire) ||
        !g_hostBase) {
        return false;
    }
    const DWORD uiTid = g_uiThreadId.load(std::memory_order_acquire);
    if (uiTid != 0 && uiTid != GetCurrentThreadId()) {
        return false;
    }

    TrackedCanvasViewEntry snapshot[kMaxTrackedCanvasViews]{};
    size_t count = 0;
    {
        std::lock_guard<std::mutex> lock(g_trackedViewsMutex);
        for (const auto& e : g_trackedViews) {
            if (e.occupied && e.pwViewObj) {
                snapshot[count++] = e;
            }
        }
    }
    if (count == 0) {
        return false;
    }
    out.hasTrackedViews = true;
    std::sort(snapshot, snapshot + count, [](const TrackedCanvasViewEntry& a, const TrackedCanvasViewEntry& b) {
        return a.stamp > b.stamp;
    });
    for (size_t i = 0; i < count; ++i) {
        CanvasTransformInfo candidate{};
        candidate.hasTrackedViews = true;
        if (ProbeCanvasTransformAtScreenPointSeh(
                g_hostBase, snapshot[i].pwViewObj, screenX, screenY,
                snapshot[i].scale, snapshot[i].rotateDeg, snapshot[i].flipH, snapshot[i].flipV,
                &candidate)) {
            out = candidate;
            return true;
        }
    }
    return false;
}

bool AcquireCanvasViewAtScreenPointSeh(
    unsigned char* base,
    void* pwViewObj,
    int32_t screenX,
    int32_t screenY,
    NativeShared* outViewSp,
    void** outHostHwnd) noexcept
{
    if (!base || !pwViewObj || !outViewSp || !outHostHwnd) return false;
    *outViewSp = NativeShared{ nullptr, nullptr };
    *outHostHwnd = nullptr;
    if (!NativeReadable(pwViewObj, 0x20)) return false;
    if (!NavigatorPreviewModule::QueryViewVisible(pwViewObj)) return false;

    bool ok = false;
    NativeShared rootViewSp{ nullptr, nullptr };
    NativeShared viewSp{ nullptr, nullptr };
    __try {
        auto getRect = reinterpret_cast<PwViewGetRectFn>(base + g_binding.rvaPwViewGetRect);
        auto convertRectToScreen = reinterpret_cast<ViewConvertRectToScreenFn>(base + g_binding.rvaViewConvertRectToScreen);
        auto getWindow = reinterpret_cast<ViewGetWindowFn>(base + g_binding.rvaViewGetWindow);
        auto toShared = reinterpret_cast<PwViewToSharedFn>(base + g_binding.rvaPwViewToShared);

        CanvasFlip::RectI localRect{};
        getRect(pwViewObj, &localRect);
        if (localRect.right <= localRect.left || localRect.bottom <= localRect.top) return false;

        CanvasFlip::RectI screenRect{};
        if (!convertRectToScreen(pwViewObj, &screenRect, &localRect) ||
            screenRect.right <= screenRect.left || screenRect.bottom <= screenRect.top) {
            return false;
        }
        if (screenX < screenRect.left || screenX >= screenRect.right ||
            screenY < screenRect.top  || screenY >= screenRect.bottom) {
            return false;
        }

        HWND foundHwnd = nullptr;
        getWindow(pwViewObj, &rootViewSp);
        if (rootViewSp.object) {
            void* pwWinObj = nullptr;
            void* pwWinCtrl = nullptr;
            LONG pwWinUses = 0;
            void* osWin = nullptr;
            HWND hostHwnd = nullptr;
            if (ReadPtrSafe(reinterpret_cast<uintptr_t>(rootViewSp.object) + 0x240, &pwWinObj, sizeof(pwWinObj)) && pwWinObj &&
                ReadPtrSafe(reinterpret_cast<uintptr_t>(rootViewSp.object) + 0x248, &pwWinCtrl, sizeof(pwWinCtrl)) && pwWinCtrl &&
                ReadPtrSafe(reinterpret_cast<uintptr_t>(pwWinCtrl) + 8, &pwWinUses, sizeof(pwWinUses)) && pwWinUses > 0 &&
                ReadPtrSafe(reinterpret_cast<uintptr_t>(pwWinObj) + g_binding.offPwWindowOsWin, &osWin, sizeof(osWin)) && osWin &&
                ReadPtrSafe(reinterpret_cast<uintptr_t>(osWin) + g_binding.offPwOsWindowHwnd, &hostHwnd, sizeof(hostHwnd)) && hostHwnd &&
                IsWindow(hostHwnd)) {
                foundHwnd = hostHwnd;
            }
        }
        ReleaseNativeShared(rootViewSp);

        toShared(pwViewObj, &viewSp);
        if (viewSp.object) {
            *outViewSp = viewSp;
            *outHostHwnd = static_cast<void*>(foundHwnd);
            viewSp = NativeShared{ nullptr, nullptr };
            ok = true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReleaseNativeShared(rootViewSp);
        ReleaseNativeShared(viewSp);
        *outViewSp = NativeShared{ nullptr, nullptr };
        *outHostHwnd = nullptr;
        ok = false;
    }
    return ok;
}

bool AcquireCanvasViewAtScreenPoint(
    std::int32_t screenX,
    std::int32_t screenY,
    NativeShared& outViewSp,
    void*& outHostHwnd) noexcept
{
    outViewSp = NativeShared{ nullptr, nullptr };
    outHostHwnd = nullptr;
    if (!nativeCallbacksActive.load(std::memory_order_acquire) ||
        !g_hooksInstalled.load(std::memory_order_acquire) ||
        !g_hostBase) {
        return false;
    }
    const DWORD uiTid = g_uiThreadId.load(std::memory_order_acquire);
    if (uiTid != 0 && uiTid != GetCurrentThreadId()) {
        return false;
    }

    TrackedCanvasViewEntry snapshot[kMaxTrackedCanvasViews]{};
    size_t count = 0;
    {
        std::lock_guard<std::mutex> lock(g_trackedViewsMutex);
        for (const auto& e : g_trackedViews) {
            if (e.occupied && e.pwViewObj) {
                snapshot[count++] = e;
            }
        }
    }
    if (count == 0) return false;
    std::sort(snapshot, snapshot + count, [](const TrackedCanvasViewEntry& a, const TrackedCanvasViewEntry& b) {
        return a.stamp > b.stamp;
    });
    for (size_t i = 0; i < count; ++i) {
        if (AcquireCanvasViewAtScreenPointSeh(
                g_hostBase, snapshot[i].pwViewObj, screenX, screenY, &outViewSp, &outHostHwnd)) {
            return true;
        }
    }
    return false;
}

void Shutdown() noexcept {
    const bool wasInstalled = g_hooksInstalled.exchange(false, std::memory_order_acq_rel);
    g_enabled.store(false, std::memory_order_release);
    g_pendingViewFlipAxis.store(static_cast<int>(CanvasFlip::Axis::None), std::memory_order_release);
    ClearTrackedCanvasViews();
    ClearFlipCache();
    ClearPendingPostApply();
    const DWORD uiTid = g_uiThreadId.load(std::memory_order_acquire);
    const bool onUiThread = (uiTid == 0 || uiTid == GetCurrentThreadId());
    uint64_t hits = 0, misses = 0, stores = 0, recycles = 0, dirtyInv = 0, nonFlips = 0;
    {
        std::lock_guard<std::mutex> lock(g_surfaceCacheMutex);
        hits = g_surfaceCache.hits;
        misses = g_surfaceCache.misses;
        stores = g_surfaceCache.stores;
        recycles = g_surfaceCache.recycles;
        dirtyInv = g_surfaceCache.dirtyInvalidations;
        nonFlips = g_surfaceCache.nonFlipTransforms;
    }
    ClearSurfaceCache(onUiThread);
    ResetHoldThrottle();
    ClearPendingEditFlip();
    if (wasInstalled) {
        char line[416];
        sprintf_s(line,
                  "CanvasFlip shutdown: revH=%llu revV=%llu whole=%llu applySt=%llu otherSt=%llu surfaceHits=%llu misses=%llu stores=%llu recycles=%llu dirtyInv=%llu nonFlip=%llu keyEv=%llu keyRepeatDrops=%llu asyncDrops=%llu",
                  static_cast<unsigned long long>(g_setRevHorzCalls.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(g_setRevVertCalls.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(g_wholeCanvasCalls.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(g_applySetTransformCalls.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(g_otherSetTransformCalls.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(hits),
                  static_cast<unsigned long long>(misses),
                  static_cast<unsigned long long>(stores),
                  static_cast<unsigned long long>(recycles),
                  static_cast<unsigned long long>(dirtyInv),
                  static_cast<unsigned long long>(nonFlips),
                  static_cast<unsigned long long>(g_keyDownEvents.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(g_keyCallbackSuppressedCount.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(g_asyncSuppressedCount.load(std::memory_order_relaxed)));
        CspIdleLog(line);
    }
}

} // namespace CanvasFlipModule
