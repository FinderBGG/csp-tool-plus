#define NOMINMAX
#include "MixPaletteModule.h"
#include "MixPaletteMath.h"
#include "CspPlus.h"
#include "NativeBridge.h"
#include "ChannelBBindings.h"
#include <atomic>
#include <cstdio>
#include <mutex>
#include <vector>

namespace MixPaletteModule {
namespace {

// Verified CSP 5.1.5.0 RVAs (SHA-256 6a80a8ff77f1b58cfbab73af6b7b3319706e0a6cbbbc44e87f09845ff5a31946).
// Hook targets (2) — audited RIP-free and 0 collisions against Channel A,
// CSP_BrushLab.dll, and all Channel B companion modules:
constexpr uintptr_t RVA_MIX_CTRL_CREATE = 0xc89850; // NativeShared*(NativeShared* out, int mode)
constexpr uintptr_t RVA_MIX_CTRL_DTOR   = 0xc872f0; // void*(void* self, unsigned flags)

// Global main URMixPaletteController* singleton maintained by 0xc89850 / 0xc872f0:
constexpr uintptr_t RVA_GLOBAL_MAIN_MIX_CTRL = 0x541b368;

// Global PWAtom objects (resolved via PWAtom::GetId @ 0x19e58f0):
constexpr uintptr_t RVA_ATOM_UNDO            = 0x5568d90; // "undo"
constexpr uintptr_t RVA_ATOM_REDO            = 0x5568db8; // "redo"
constexpr uintptr_t RVA_ATOM_CLEAR           = 0x5568e58; // "clear"
constexpr uintptr_t RVA_ATOM_EDIT_PAINT      = 0x53ecd98; // "editpaint" (编辑 -> 填充)
constexpr uintptr_t RVA_ATOM_VIEW_ZOOM_IN    = 0x53f4818; // "viewzoomin"
constexpr uintptr_t RVA_ATOM_VIEW_ZOOM_IN2   = 0x559c098; // "viewzoomin" (alt)
constexpr uintptr_t RVA_ATOM_VIEW_ZOOM_OUT   = 0x53f4840; // "viewzoomout"
constexpr uintptr_t RVA_ATOM_VIEW_ZOOM_OUT2  = 0x559c0c0; // "viewzoomout" (alt)
constexpr uintptr_t RVA_ATOM_VIEW_RESET      = 0x53f48e0; // "viewreset"
constexpr uintptr_t RVA_ATOM_VIEW_WHOLE_SIZE = 0x53f48b8; // "viewwholesize"
constexpr uintptr_t RVA_ATOM_VIEW_PIXEL_SIZE = 0x53f4868; // "viewpixelsize"
constexpr uintptr_t RVA_ATOM_VIEW_FITTING    = 0x53f4908; // "viewfitting"

// Verified auxiliary native helpers (guard-verified >= 12 bytes, never hooked):
constexpr uintptr_t RVA_PWATOM_GET_ID             = 0x19e58f0; // unsigned(void* atomObj)
constexpr uintptr_t RVA_CMD_BLOCK1                = 0x1a0afc0; // int()
constexpr uintptr_t RVA_CMD_BLOCK2                = 0x1a7afa0; // int()
constexpr uintptr_t RVA_MIX_CTRL_LOCK_MODEL       = 0x02c3e70; // NativeShared*(void* ctrl, NativeShared* out)
constexpr uintptr_t RVA_MIX_MODEL_GET_DOC         = 0x0c90810; // NativeShared*(void* model, NativeShared* out)
constexpr uintptr_t RVA_MIX_MODEL_CAN_UNDO        = 0x0c8f150; // int(void* model)
constexpr uintptr_t RVA_MIX_MODEL_UNDO            = 0x0c949d0; // void(void* model)
constexpr uintptr_t RVA_MIX_MODEL_CAN_REDO        = 0x0c8ee20; // int(void* model)
constexpr uintptr_t RVA_MIX_MODEL_REDO            = 0x0c93be0; // void(void* model)
constexpr uintptr_t RVA_MIX_MODEL_CAN_CLEAR       = 0x0c8eb60; // int(void* model)
constexpr uintptr_t RVA_MIX_MODEL_CLEAR           = 0x0c8f770; // void(void* model)
constexpr uintptr_t RVA_DOC_CAN_FILL              = 0x0560a50; // int(NativeShared* docByVal)
constexpr uintptr_t RVA_DOC_FILL                  = 0x0580f50; // void(NativeShared* docByVal)
constexpr uintptr_t RVA_MIX_VIEW_CAN_ZOOM_IN      = 0x0c97360; // int(NativeShared* viewByVal)
constexpr uintptr_t RVA_MIX_VIEW_ZOOM_IN          = 0x0c9ec20; // void(NativeShared* viewByVal)
constexpr uintptr_t RVA_MIX_VIEW_CAN_ZOOM_OUT     = 0x0c97510; // int(NativeShared* viewByVal)
constexpr uintptr_t RVA_MIX_VIEW_ZOOM_OUT         = 0x0c9edc0; // void(NativeShared* viewByVal)
constexpr uintptr_t RVA_MIX_VIEW_CAN_DEFAULT_SIZE = 0x0c97210; // int(NativeShared* viewByVal)
constexpr uintptr_t RVA_MIX_VIEW_DEFAULT_SIZE     = 0x0c9ea30; // void(NativeShared* viewByVal)
constexpr uintptr_t RVA_PWVIEW_IS_VISIBLE         = 0x19cfd90; // int(void* view)
constexpr uintptr_t RVA_PWVIEW_GET_RECT           = 0x19c7500; // RectI*(void* view, RectI* out)
constexpr uintptr_t RVA_PWVIEW_CONVERT_PT_FROM_SC = 0x19cda30; // int(void* view, int32_t* outPt, const int32_t* inPt)
constexpr uintptr_t RVA_PWVIEW_CONVERT_RECT_TO_SC = 0x19d07a0; // int(void* view, RectI* outRect, const RectI* inRect)
constexpr uintptr_t RVA_PWVIEW_GET_WINDOW         = 0x19cd130; // NativeShared*(void* view, NativeShared* out)

// Verified object layout offsets (CSP 5.1.5):
constexpr size_t OFF_MIX_CTRL_VIEW_PX        = 0x038;
constexpr size_t OFF_MIX_CTRL_VIEW_PN        = 0x040;
constexpr size_t OFF_MIX_VIEW_CANVAS_VIEW_PX = 0x410;
constexpr size_t OFF_MIX_VIEW_CANVAS_VIEW_PN = 0x418;
constexpr size_t OFF_MIX_MODEL_DOC_PX        = 0x0d8;

// Clean complete-instruction RIP-free hook prologues:
constexpr unsigned char GUARD_MIX_CTRL_CREATE[15] = {
    0x48, 0x89, 0x4c, 0x24, 0x08, 0x53, 0x55, 0x56, 0x57, 0x41, 0x56, 0x48, 0x83, 0xec, 0x40
};
constexpr unsigned char GUARD_MIX_CTRL_DTOR[13] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0xd9
};

// Auxiliary helper byte guards (all >= 12 bytes):
constexpr unsigned char GUARD_PWATOM_GET_ID[14] = {
    0x40, 0x53, 0x48, 0x83, 0xec, 0x30, 0x48, 0x8b, 0xd9, 0x48, 0x89, 0x4c, 0x24, 0x28
};
constexpr unsigned char GUARD_CMD_BLOCK1[12] = {
    0x48, 0x83, 0xec, 0x38, 0xe8, 0x37, 0xb0, 0x13, 0x00, 0x48, 0x8b, 0xd0
};
constexpr unsigned char GUARD_CMD_BLOCK2[12] = {
    0x33, 0xc0, 0x39, 0x05, 0xc0, 0xfc, 0xae, 0x03, 0x0f, 0x95, 0xc0, 0xc3
};
constexpr unsigned char GUARD_MIX_CTRL_LOCK_MODEL[13] = {
    0x45, 0x33, 0xd2, 0x4c, 0x8b, 0xc9, 0x4c, 0x89, 0x12, 0x4c, 0x8b, 0x41, 0x70
};
constexpr unsigned char GUARD_MIX_MODEL_GET_DOC[17] = {
    0x48, 0x8b, 0x81, 0xd8, 0x00, 0x00, 0x00, 0x48, 0x89, 0x02, 0x4c, 0x8b, 0x81, 0xe0, 0x00, 0x00, 0x00
};
constexpr unsigned char GUARD_MIX_MODEL_CAN_UNDO[16] = {
    0x48, 0x8b, 0x89, 0xd8, 0x00, 0x00, 0x00, 0x48, 0x85, 0xc9, 0x0f, 0x85, 0x40, 0xf5, 0xf3, 0x00
};
constexpr unsigned char GUARD_MIX_MODEL_UNDO[16] = {
    0x48, 0x8b, 0x89, 0xd8, 0x00, 0x00, 0x00, 0x48, 0x85, 0xc9, 0x0f, 0x85, 0xe0, 0xc7, 0xf3, 0x00
};
constexpr unsigned char GUARD_MIX_MODEL_CAN_REDO[16] = {
    0x48, 0x8b, 0x89, 0xd8, 0x00, 0x00, 0x00, 0x48, 0x85, 0xc9, 0x0f, 0x85, 0x70, 0xf7, 0xf3, 0x00
};
constexpr unsigned char GUARD_MIX_MODEL_REDO[16] = {
    0x48, 0x8b, 0x89, 0xd8, 0x00, 0x00, 0x00, 0x48, 0x85, 0xc9, 0x0f, 0x85, 0xe0, 0xca, 0xf3, 0x00
};
constexpr unsigned char GUARD_MIX_MODEL_CAN_CLEAR[12] = {
    0x33, 0xc0, 0x48, 0x39, 0x81, 0xd8, 0x00, 0x00, 0x00, 0x0f, 0x95, 0xc0
};
constexpr unsigned char GUARD_MIX_MODEL_CLEAR[15] = {
    0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48, 0x89, 0x7c, 0x24, 0x20
};
constexpr unsigned char GUARD_DOC_CAN_FILL[15] = {
    0x48, 0x89, 0x5c, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x48, 0x89, 0x4c, 0x24, 0x08
};
constexpr unsigned char GUARD_DOC_FILL[13] = {
    0x48, 0x89, 0x5c, 0x24, 0x10, 0x57, 0x48, 0x81, 0xec, 0x20, 0x01, 0x00, 0x00
};
constexpr unsigned char GUARD_MIX_VIEW_CAN_ZOOM_IN[15] = {
    0x48, 0x89, 0x5c, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x48, 0x89, 0x4c, 0x24, 0x08
};
constexpr unsigned char GUARD_MIX_VIEW_ZOOM_IN[15] = {
    0x48, 0x89, 0x5c, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x48, 0x89, 0x4c, 0x24, 0x08
};
constexpr unsigned char GUARD_MIX_VIEW_CAN_ZOOM_OUT[15] = {
    0x48, 0x89, 0x5c, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x48, 0x89, 0x4c, 0x24, 0x08
};
constexpr unsigned char GUARD_MIX_VIEW_ZOOM_OUT[15] = {
    0x48, 0x89, 0x5c, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x48, 0x89, 0x4c, 0x24, 0x08
};
constexpr unsigned char GUARD_MIX_VIEW_CAN_DEFAULT_SIZE[15] = {
    0x48, 0x89, 0x5c, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x48, 0x89, 0x4c, 0x24, 0x08
};
constexpr unsigned char GUARD_MIX_VIEW_DEFAULT_SIZE[15] = {
    0x48, 0x89, 0x5c, 0x24, 0x18, 0x48, 0x89, 0x4c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x40
};
constexpr unsigned char GUARD_PWVIEW_IS_VISIBLE[14] = {
    0x48, 0x83, 0xec, 0x58, 0x83, 0xb9, 0xcc, 0x00, 0x00, 0x00, 0x00, 0x48, 0x8b, 0xd1
};
constexpr unsigned char GUARD_PWVIEW_GET_RECT[12] = {
    0x40, 0x53, 0x48, 0x83, 0xec, 0x50, 0x48, 0x8b, 0x05, 0x1b, 0x3e, 0x80
};
constexpr unsigned char GUARD_PWVIEW_CONVERT_PT_FROM_SC[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x55, 0x57, 0x41, 0x54, 0x41, 0x56
};
constexpr unsigned char GUARD_PWVIEW_CONVERT_RECT_TO_SC[16] = {
    0x40, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8d, 0x6c, 0x24, 0xd9
};
constexpr unsigned char GUARD_PWVIEW_GET_WINDOW[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x20, 0x56, 0x57, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xec
};

struct RectI {
    int32_t left = 0;
    int32_t top = 0;
    int32_t right = 0;
    int32_t bottom = 0;
};

using MixCtrlCreateFn      = NativeShared*(*)(NativeShared*, int);
using MixCtrlDtorFn        = void*(*)(void*, unsigned);
using AtomGetIdFn          = uint32_t(*)(void*);
using CmdBlockFn           = int(*)();
using MixLockModelFn       = NativeShared*(*)(void*, NativeShared*);
using MixModelGetDocFn     = NativeShared*(*)(void*, NativeShared*);
using MixModelQueryFn      = int(*)(void*);
using MixModelVoidFn       = void(*)(void*);
using SharedByValQueryFn   = int(*)(NativeShared*);
using SharedByValVoidFn    = void(*)(NativeShared*);
using PwViewIsVisibleFn    = int(*)(void*);
using PwViewGetRectFn      = RectI*(*)(void*, RectI*);
using PwViewConvertPtFn    = int(*)(void*, int32_t*, const int32_t*);
using PwViewConvertRectFn  = int(*)(void*, RectI*, const RectI*);
using PwViewGetWindowFn    = NativeShared*(*)(void*, NativeShared*);

unsigned char* g_hostBase = nullptr;
CspProfileV2::MixPaletteBinding g_binding{};
MixCtrlCreateFn g_origCreate = nullptr;
MixCtrlDtorFn g_origDtor = nullptr;

std::atomic<bool> g_supportedHost{false};
std::atomic<bool> g_hooksInstalled{false};
std::atomic<bool> g_requested{true};
std::atomic<bool> g_enabled{true};

std::mutex g_registryMutex;
MixPalette::ControllerRegistry g_registry;

std::mutex g_atomMutex;
bool g_atomsResolved = false;
MixPalette::CommandAtomIds g_atoms{};

thread_local int g_reentryDepth = 0;

struct ReentryGuard {
    ReentryGuard() noexcept { ++g_reentryDepth; }
    ~ReentryGuard() noexcept { --g_reentryDepth; }
};

bool TryRetainNativeShared(const NativeShared& src, NativeShared* dst) noexcept {
    if (!dst || !src.object || !src.control || !NativeReadable(src.control, 16)) return false;
    auto* uses = reinterpret_cast<volatile LONG*>(static_cast<unsigned char*>(src.control) + 8);
    for (;;) {
        LONG cur = InterlockedCompareExchange(uses, 0, 0);
        if (cur <= 0) return false;
        if (InterlockedCompareExchange(uses, cur + 1, cur) == cur) {
            *dst = src;
            return true;
        }
    }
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

bool ReadPtrSafe(uintptr_t addr, void* dst, size_t size) noexcept {
    if (!addr || !dst || !size) return false;
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(addr), dst, size, &got) != FALSE && got == size;
}

bool CheckAllGuards(unsigned char* base) noexcept {
    struct GuardEntry { uintptr_t rva; const unsigned char* bytes; size_t size; const char* name; };
    const GuardEntry guards[] = {
        {RVA_MIX_CTRL_CREATE,           GUARD_MIX_CTRL_CREATE,           sizeof(GUARD_MIX_CTRL_CREATE),           "MixCtrl::Create"},
        {RVA_MIX_CTRL_DTOR,             GUARD_MIX_CTRL_DTOR,             sizeof(GUARD_MIX_CTRL_DTOR),             "MixCtrl::Dtor"},
        {RVA_PWATOM_GET_ID,             GUARD_PWATOM_GET_ID,             sizeof(GUARD_PWATOM_GET_ID),             "PWAtom::GetId"},
        {RVA_CMD_BLOCK1,                GUARD_CMD_BLOCK1,                sizeof(GUARD_CMD_BLOCK1),                "CmdBlock1"},
        {RVA_CMD_BLOCK2,                GUARD_CMD_BLOCK2,                sizeof(GUARD_CMD_BLOCK2),                "CmdBlock2"},
        {RVA_MIX_CTRL_LOCK_MODEL,       GUARD_MIX_CTRL_LOCK_MODEL,       sizeof(GUARD_MIX_CTRL_LOCK_MODEL),       "MixCtrl::LockModel"},
        {RVA_MIX_MODEL_GET_DOC,         GUARD_MIX_MODEL_GET_DOC,         sizeof(GUARD_MIX_MODEL_GET_DOC),         "MixModel::GetDoc"},
        {RVA_MIX_MODEL_CAN_UNDO,        GUARD_MIX_MODEL_CAN_UNDO,        sizeof(GUARD_MIX_MODEL_CAN_UNDO),        "MixModel::CanUndo"},
        {RVA_MIX_MODEL_UNDO,            GUARD_MIX_MODEL_UNDO,            sizeof(GUARD_MIX_MODEL_UNDO),            "MixModel::Undo"},
        {RVA_MIX_MODEL_CAN_REDO,        GUARD_MIX_MODEL_CAN_REDO,        sizeof(GUARD_MIX_MODEL_CAN_REDO),        "MixModel::CanRedo"},
        {RVA_MIX_MODEL_REDO,            GUARD_MIX_MODEL_REDO,            sizeof(GUARD_MIX_MODEL_REDO),            "MixModel::Redo"},
        {RVA_MIX_MODEL_CAN_CLEAR,       GUARD_MIX_MODEL_CAN_CLEAR,       sizeof(GUARD_MIX_MODEL_CAN_CLEAR),       "MixModel::CanClear"},
        {RVA_MIX_MODEL_CLEAR,           GUARD_MIX_MODEL_CLEAR,           sizeof(GUARD_MIX_MODEL_CLEAR),           "MixModel::Clear"},
        {RVA_DOC_CAN_FILL,              GUARD_DOC_CAN_FILL,              sizeof(GUARD_DOC_CAN_FILL),              "Doc::CanFill"},
        {RVA_DOC_FILL,                  GUARD_DOC_FILL,                  sizeof(GUARD_DOC_FILL),                  "Doc::Fill"},
        {RVA_MIX_VIEW_CAN_ZOOM_IN,      GUARD_MIX_VIEW_CAN_ZOOM_IN,      sizeof(GUARD_MIX_VIEW_CAN_ZOOM_IN),      "MixView::CanZoomIn"},
        {RVA_MIX_VIEW_ZOOM_IN,          GUARD_MIX_VIEW_ZOOM_IN,          sizeof(GUARD_MIX_VIEW_ZOOM_IN),          "MixView::ZoomIn"},
        {RVA_MIX_VIEW_CAN_ZOOM_OUT,     GUARD_MIX_VIEW_CAN_ZOOM_OUT,     sizeof(GUARD_MIX_VIEW_CAN_ZOOM_OUT),     "MixView::CanZoomOut"},
        {RVA_MIX_VIEW_ZOOM_OUT,         GUARD_MIX_VIEW_ZOOM_OUT,         sizeof(GUARD_MIX_VIEW_ZOOM_OUT),         "MixView::ZoomOut"},
        {RVA_MIX_VIEW_CAN_DEFAULT_SIZE, GUARD_MIX_VIEW_CAN_DEFAULT_SIZE, sizeof(GUARD_MIX_VIEW_CAN_DEFAULT_SIZE), "MixView::CanDefaultSize"},
        {RVA_MIX_VIEW_DEFAULT_SIZE,     GUARD_MIX_VIEW_DEFAULT_SIZE,     sizeof(GUARD_MIX_VIEW_DEFAULT_SIZE),     "MixView::DefaultSize"},
        {RVA_PWVIEW_IS_VISIBLE,         GUARD_PWVIEW_IS_VISIBLE,         sizeof(GUARD_PWVIEW_IS_VISIBLE),         "PWView::IsVisible"},
        {RVA_PWVIEW_GET_RECT,           GUARD_PWVIEW_GET_RECT,           sizeof(GUARD_PWVIEW_GET_RECT),           "PWView::GetRect"},
        {RVA_PWVIEW_CONVERT_PT_FROM_SC, GUARD_PWVIEW_CONVERT_PT_FROM_SC, sizeof(GUARD_PWVIEW_CONVERT_PT_FROM_SC), "PWView::ConvertPtFromScreen"},
        {RVA_PWVIEW_CONVERT_RECT_TO_SC, GUARD_PWVIEW_CONVERT_RECT_TO_SC, sizeof(GUARD_PWVIEW_CONVERT_RECT_TO_SC), "PWView::ConvertRectToScreen"},
        {RVA_PWVIEW_GET_WINDOW,         GUARD_PWVIEW_GET_WINDOW,         sizeof(GUARD_PWVIEW_GET_WINDOW),         "PWView::GetWindow"},
    };
    for (const auto& g : guards) {
        if (!NativeBytesMatch(base + g.rva, g.bytes, g.size)) {
            char line[192];
            sprintf_s(line, "MixPaletteOptimize: guard mismatch at %s (RVA 0x%llx); module disabled.",
                      g.name, static_cast<unsigned long long>(g.rva));
            CspIdleLog(line);
            return false;
        }
    }
    return true;
}

void ResolveCommandAtomsSeh(unsigned char* base, MixPalette::CommandAtomIds* out) noexcept {
    __try {
        auto getId = reinterpret_cast<AtomGetIdFn>(base + g_binding.rvaGetAtomId);
        out->undo          = getId(base + g_binding.rvaAtomUndo);
        out->redo          = getId(base + g_binding.rvaAtomRedo);
        out->clear         = getId(base + g_binding.rvaAtomClear);
        out->fill          = getId(base + g_binding.rvaAtomEditPaint);
        out->zoomIn        = getId(base + g_binding.rvaAtomViewZoomIn);
        out->zoomInAlt     = getId(base + g_binding.rvaAtomViewZoomIn2);
        out->zoomOut       = getId(base + g_binding.rvaAtomViewZoomOut);
        out->zoomOutAlt    = getId(base + g_binding.rvaAtomViewZoomOut2);
        out->viewReset     = getId(base + g_binding.rvaAtomViewReset);
        out->viewWholeSize = getId(base + g_binding.rvaAtomViewWholeSize);
        out->viewPixelSize = getId(base + g_binding.rvaAtomViewPixelSize);
        out->viewFitting   = getId(base + g_binding.rvaAtomViewFitting);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *out = MixPalette::CommandAtomIds{};
    }
}

MixPalette::Action ClassifyAtom(uint32_t commandAtomId) noexcept {
    if (!g_hostBase || commandAtomId == 0) return MixPalette::Action::None;
    MixPalette::CommandAtomIds local{};
    {
        std::lock_guard<std::mutex> lock(g_atomMutex);
        if (!g_atomsResolved) {
            ResolveCommandAtomsSeh(g_hostBase, &g_atoms);
            if (g_atoms.undo && g_atoms.redo && g_atoms.clear) {
                g_atomsResolved = true;
            }
        }
        local = g_atoms;
    }
    return MixPalette::ClassifyCommand(commandAtomId, local);
}

bool IsModalCommandBlockedSeh(unsigned char* base) noexcept {
    __try {
        auto b1 = reinterpret_cast<CmdBlockFn>(base + g_binding.rvaCmdBlock1);
        auto b2 = reinterpret_cast<CmdBlockFn>(base + g_binding.rvaCmdBlock2);
        return (b1() != 0) || (b2() != 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return true;
    }
}

bool IsTextEditFocused() noexcept {
    HWND focus = GetFocus();
    if (!focus) return false;
    wchar_t cls[64]{};
    if (GetClassNameW(focus, cls, static_cast<int>(_countof(cls))) <= 0) return false;
    return MixPalette::IsTextInputWindowClass(cls);
}

// Resolve host HWND from a PWView* via the verified chain:
//   PWView::GetWindow             -> PWSash* (root PWView) or PWWindow*
//   PWSash + 0x240 / +0x248       -> weak_ptr<PWWindow> (verify ctrl uses > 0)
//   PWWindow + offPwWindowOsWin   -> PWOSWindow*
//   PWOSWindow + offPwOsWindowHwnd-> HWND
HWND ExtractHostHwndFromPwWindowObj(void* winObj) noexcept {
    if (!winObj) return nullptr;
    const uintptr_t winAddr = reinterpret_cast<uintptr_t>(winObj);
    auto probePwWindow = [](uintptr_t pwWinAddr) noexcept -> HWND {
        uintptr_t osWinAddr = 0;
        if (ReadPtrSafe(pwWinAddr + g_binding.offPwWindowOsWin, &osWinAddr, sizeof(osWinAddr)) && osWinAddr >= 0x10000) {
            HWND h = nullptr;
            if (ReadPtrSafe(osWinAddr + g_binding.offPwOsWindowHwnd, &h, sizeof(h)) && h && IsWindow(h)) return h;
        }
        return nullptr;
    };
    // Primary path: PWSash weak_ptr<PWWindow> at +0x240 (object) / +0x248 (control block).
    uintptr_t pwWinObj = 0;
    uintptr_t pwWinCtrl = 0;
    LONG pwWinUses = 0;
    if (ReadPtrSafe(winAddr + 0x240, &pwWinObj, sizeof(pwWinObj)) && pwWinObj >= 0x10000 &&
        ReadPtrSafe(winAddr + 0x248, &pwWinCtrl, sizeof(pwWinCtrl)) && pwWinCtrl >= 0x10000 &&
        ReadPtrSafe(pwWinCtrl + 8, &pwWinUses, sizeof(pwWinUses)) && pwWinUses > 0) {
        if (HWND h = probePwWindow(pwWinObj)) return h;
    }
    // Fallback path: direct PWWindow*.
    return probePwWindow(winAddr);
}

bool IsPointOccludedForHost(POINT screenPt, HWND hostHwnd) noexcept {
    if (!hostHwnd || !IsWindow(hostHwnd)) return true;
    HWND hostRoot = GetAncestor(hostHwnd, GA_ROOT);
    if (!hostRoot) hostRoot = hostHwnd;
    HWND hit = WindowFromPoint(screenPt);
    if (!hit) return true;
    auto matchesHost = [&](HWND cand) noexcept {
        if (!cand) return false;
        if (cand == hostHwnd || cand == hostRoot) return true;
        if (IsChild(hostHwnd, cand) || IsChild(hostRoot, cand)) return true;
        HWND candRoot = GetAncestor(cand, GA_ROOT);
        return candRoot == hostRoot;
    };
    if (matchesHost(hit)) return false;
    // Walk Z-order from top-most to skip WS_EX_TRANSPARENT overlays (e.g., cursor/HUD overlays).
    for (HWND cur = GetTopWindow(nullptr); cur; cur = GetWindow(cur, GW_HWNDNEXT)) {
        if (!IsWindowVisible(cur) || IsIconic(cur)) continue;
        RECT r{};
        if (!GetWindowRect(cur, &r) || !PtInRect(&r, screenPt)) continue;
        const LONG_PTR ex = GetWindowLongPtrW(cur, GWL_EXSTYLE);
        if ((ex & WS_EX_TRANSPARENT) != 0) continue;
        return !matchesHost(cur);
    }
    return true;
}

struct HitMixTarget {
    bool matched = false;
    NativeShared viewSp{};
    NativeShared modelSp{};
};

void ProbeControllerSeh(
    unsigned char* base,
    uintptr_t ctrlAddr,
    POINT cursorPt,
    bool textInputFocused,
    HitMixTarget* outTarget) noexcept
{
    NativeShared viewSp{};
    NativeShared winSp{};
    NativeShared modelSp{};
    __try {
        if (!ctrlAddr || !NativeReadable(reinterpret_cast<void*>(ctrlAddr), 0x78)) return;

        // Safely inspect [ctrl + 0x38 / +0x40] without lazily creating a view!
        NativeShared rawView{};
        if (!ReadPtrSafe(ctrlAddr + OFF_MIX_CTRL_VIEW_PX, &rawView, sizeof(rawView))) return;
        if (!rawView.object || !NativeReadable(rawView.object, OFF_MIX_VIEW_CANVAS_VIEW_PN + sizeof(void*))) return;
        if (!TryRetainNativeShared(rawView, &viewSp)) return;

        auto isVisibleFn = reinterpret_cast<PwViewIsVisibleFn>(base + g_binding.rvaPwViewIsVisible);
        const bool viewVisible = (isVisibleFn(viewSp.object) != 0);

        void* canvasViewObj = nullptr;
        ReadPtrSafe(reinterpret_cast<uintptr_t>(viewSp.object) + OFF_MIX_VIEW_CANVAS_VIEW_PX,
                    &canvasViewObj, sizeof(canvasViewObj));
        const bool canvasViewVisible = canvasViewObj != nullptr &&
            NativeReadable(canvasViewObj, 0xd4) &&
            (isVisibleFn(canvasViewObj) != 0);

        auto getWinFn = reinterpret_cast<PwViewGetWindowFn>(base + g_binding.rvaPwViewGetWindow);
        getWinFn(viewSp.object, &winSp);
        HWND hostHwnd = ExtractHostHwndFromPwWindowObj(winSp.object);

        MixPalette::HitTestInput hit{};
        hit.viewVisible = viewVisible;
        hit.canvasViewVisible = canvasViewVisible;
        hit.hwndValid = hostHwnd != nullptr && IsWindow(hostHwnd) != FALSE;
        hit.hwndVisible = hit.hwndValid && IsWindowVisible(hostHwnd) != FALSE;
        hit.hwndEnabled = hit.hwndValid && IsWindowEnabled(hostHwnd) != FALSE;
        hit.hwndIconic = hit.hwndValid && IsIconic(hostHwnd) != FALSE;
        hit.textInputFocused = textInputFocused;

        if (hit.viewVisible && hit.canvasViewVisible &&
            hit.hwndValid && hit.hwndVisible && hit.hwndEnabled && !hit.hwndIconic && !hit.textInputFocused) {
            auto getRectFn = reinterpret_cast<PwViewGetRectFn>(base + g_binding.rvaPwViewGetRect);
            RectI localRect{};
            getRectFn(viewSp.object, &localRect);

            // Prefer CSP's native ConvertRectToScreen (battle-tested DPI-aware across 100%-200%
            // & mixed-DPI multi-monitor setups), falling back to ConvertPointFromScreen in localRect space.
            auto convertRectFn = reinterpret_cast<PwViewConvertRectFn>(base + g_binding.rvaPwViewConvertRectToSc);
            RectI screenRect{};
            if (convertRectFn(viewSp.object, &screenRect, &localRect) != 0 &&
                screenRect.right > screenRect.left && screenRect.bottom > screenRect.top) {
                hit.cursorX = cursorPt.x;
                hit.cursorY = cursorPt.y;
                hit.rectLeft = screenRect.left;
                hit.rectTop = screenRect.top;
                hit.rectRight = screenRect.right;
                hit.rectBottom = screenRect.bottom;
            } else if (localRect.right > localRect.left && localRect.bottom > localRect.top) {
                auto convertPtFn = reinterpret_cast<PwViewConvertPtFn>(base + g_binding.rvaPwViewConvertPtFromSc);
                int32_t inPt[2] = {cursorPt.x, cursorPt.y};
                int32_t outPt[2] = {0, 0};
                if (convertPtFn(viewSp.object, outPt, inPt) != 0) {
                    hit.cursorX = outPt[0];
                    hit.cursorY = outPt[1];
                    hit.rectLeft = localRect.left;
                    hit.rectTop = localRect.top;
                    hit.rectRight = localRect.right;
                    hit.rectBottom = localRect.bottom;
                }
            }

            // Only run Z-order occlusion check after the cheap point-in-rect check passes.
            if (MixPalette::PointInRect(hit.cursorX, hit.cursorY, hit.rectLeft, hit.rectTop, hit.rectRight, hit.rectBottom)) {
                hit.occludedByOtherWindow = IsPointOccludedForHost(cursorPt, hostHwnd);
            } else {
                hit.occludedByOtherWindow = true;
            }
        }

        if (MixPalette::ShouldRouteToMixPalette(true, false, g_reentryDepth, 0, hit)) {
            auto lockModelFn = reinterpret_cast<MixLockModelFn>(base + g_binding.rvaCtrlLockModel);
            lockModelFn(reinterpret_cast<void*>(ctrlAddr), &modelSp);
            if (modelSp.object && NativeReadable(modelSp.object, g_binding.offMixModelDocPx + sizeof(void*))) {
                outTarget->matched = true;
                outTarget->viewSp = viewSp;
                outTarget->modelSp = modelSp;
                viewSp = NativeShared{};
                modelSp = NativeShared{};
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        outTarget->matched = false;
    }
    ReleaseNativeShared(winSp);
    ReleaseNativeShared(modelSp);
    ReleaseNativeShared(viewSp);
}

bool FindMixTargetUnderCursor(HitMixTarget& outTarget) noexcept {
    if (!g_hostBase) return false;
    POINT cursorPt{};
    if (!GetCursorPos(&cursorPt)) return false;
    const bool textFocused = IsTextEditFocused();
    if (textFocused) return false;

    uintptr_t fallbackMain = 0;
    ReadPtrSafe(reinterpret_cast<uintptr_t>(g_hostBase + g_binding.rvaMainMixCtrlGlobal),
                &fallbackMain, sizeof(fallbackMain));

    std::vector<uintptr_t> candidates;
    {
        std::lock_guard<std::mutex> lock(g_registryMutex);
        candidates = g_registry.SnapshotWithFallback(fallbackMain);
    }
    for (uintptr_t ctrlAddr : candidates) {
        HitMixTarget probe{};
        ProbeControllerSeh(g_hostBase, ctrlAddr, cursorPt, textFocused, &probe);
        if (probe.matched) {
            outTarget = probe;
            return true;
        }
    }
    return false;
}

bool QueryActionCanRunSeh(unsigned char* base, MixPalette::Action action, const HitMixTarget& target) noexcept {
    NativeShared docSp{};
    bool result = false;
    __try {
        switch (action) {
        case MixPalette::Action::Undo:
            result = reinterpret_cast<MixModelQueryFn>(base + g_binding.rvaModelCanUndo)(target.modelSp.object) != 0;
            break;
        case MixPalette::Action::Redo:
            result = reinterpret_cast<MixModelQueryFn>(base + g_binding.rvaModelCanRedo)(target.modelSp.object) != 0;
            break;
        case MixPalette::Action::Clear:
            result = reinterpret_cast<MixModelQueryFn>(base + g_binding.rvaModelCanClear)(target.modelSp.object) != 0;
            break;
        case MixPalette::Action::Fill: {
            reinterpret_cast<MixModelGetDocFn>(base + g_binding.rvaModelGetDoc)(target.modelSp.object, &docSp);
            if (docSp.object) {
                NativeShared arg = RetainNative(docSp); // callee consumes 1 strong ref
                result = reinterpret_cast<SharedByValQueryFn>(base + g_binding.rvaDocCanFill)(&arg) != 0;
            }
            break;
        }
        case MixPalette::Action::ZoomIn: {
            NativeShared arg = RetainNative(target.viewSp); // callee consumes 1 strong ref
            result = reinterpret_cast<SharedByValQueryFn>(base + g_binding.rvaViewCanZoomIn)(&arg) != 0;
            break;
        }
        case MixPalette::Action::ZoomOut: {
            NativeShared arg = RetainNative(target.viewSp); // callee consumes 1 strong ref
            result = reinterpret_cast<SharedByValQueryFn>(base + g_binding.rvaViewCanZoomOut)(&arg) != 0;
            break;
        }
        case MixPalette::Action::ResetView: {
            NativeShared arg = RetainNative(target.viewSp); // callee consumes 1 strong ref
            result = reinterpret_cast<SharedByValQueryFn>(base + g_binding.rvaViewCanDefaultSize)(&arg) != 0;
            break;
        }
        default:
            result = false;
            break;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        result = false;
    }
    ReleaseNativeShared(docSp);
    return result;
}

void ExecuteActionSeh(unsigned char* base, MixPalette::Action action, const HitMixTarget& target) noexcept {
    NativeShared docSp{};
    __try {
        switch (action) {
        case MixPalette::Action::Undo:
            reinterpret_cast<MixModelVoidFn>(base + g_binding.rvaModelUndo)(target.modelSp.object);
            break;
        case MixPalette::Action::Redo:
            reinterpret_cast<MixModelVoidFn>(base + g_binding.rvaModelRedo)(target.modelSp.object);
            break;
        case MixPalette::Action::Clear:
            reinterpret_cast<MixModelVoidFn>(base + g_binding.rvaModelClear)(target.modelSp.object);
            break;
        case MixPalette::Action::Fill: {
            reinterpret_cast<MixModelGetDocFn>(base + g_binding.rvaModelGetDoc)(target.modelSp.object, &docSp);
            if (docSp.object) {
                NativeShared arg = RetainNative(docSp); // callee consumes 1 strong ref
                reinterpret_cast<SharedByValVoidFn>(base + g_binding.rvaDocFill)(&arg);
            }
            break;
        }
        case MixPalette::Action::ZoomIn: {
            NativeShared arg = RetainNative(target.viewSp); // callee consumes 1 strong ref
            reinterpret_cast<SharedByValVoidFn>(base + g_binding.rvaViewZoomIn)(&arg);
            break;
        }
        case MixPalette::Action::ZoomOut: {
            NativeShared arg = RetainNative(target.viewSp); // callee consumes 1 strong ref
            reinterpret_cast<SharedByValVoidFn>(base + g_binding.rvaViewZoomOut)(&arg);
            break;
        }
        case MixPalette::Action::ResetView: {
            NativeShared arg = RetainNative(target.viewSp); // callee consumes 1 strong ref
            reinterpret_cast<SharedByValVoidFn>(base + g_binding.rvaViewDefaultSize)(&arg);
            break;
        }
        default:
            break;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        CspIdleLog("MixPaletteOptimize: SEH caught during unified Color Mixing action execution.");
    }
    ReleaseNativeShared(docSp);
}

const char* ActionName(MixPalette::Action action) noexcept {
    switch (action) {
    case MixPalette::Action::Undo:      return "Undo";
    case MixPalette::Action::Redo:      return "Redo";
    case MixPalette::Action::Clear:     return "Clear";
    case MixPalette::Action::Fill:      return "Fill";
    case MixPalette::Action::ZoomIn:    return "ZoomIn";
    case MixPalette::Action::ZoomOut:   return "ZoomOut";
    case MixPalette::Action::ResetView: return "ResetView";
    default:                            return "None";
    }
}

NativeShared* HookMixCtrlCreate(NativeShared* outSp, int mode) {
    NativeShared* res = g_origCreate(outSp, mode);
    if (nativeCallbacksActive.load(std::memory_order_acquire) && outSp && outSp->object) {
        std::lock_guard<std::mutex> lock(g_registryMutex);
        g_registry.Register(reinterpret_cast<uintptr_t>(outSp->object));
    }
    return res;
}

void* HookMixCtrlDtor(void* self, unsigned flags) {
    if (self) {
        std::lock_guard<std::mutex> lock(g_registryMutex);
        g_registry.Unregister(reinterpret_cast<uintptr_t>(self));
    }
    return g_origDtor(self, flags);
}

bool HandleCommandCommon(uint32_t commandAtomId, bool isQuery, bool* enabledOut) noexcept {
    if (!g_hooksInstalled.load(std::memory_order_acquire) ||
        !g_enabled.load(std::memory_order_acquire) ||
        !nativeCallbacksActive.load(std::memory_order_acquire) ||
        !g_hostBase ||
        g_reentryDepth > 0) {
        return false;
    }

    const MixPalette::Action action = ClassifyAtom(commandAtomId);
    if (action == MixPalette::Action::None) return false;

    if (IsModalCommandBlockedSeh(g_hostBase)) return false;

    HitMixTarget target{};
    if (!FindMixTargetUnderCursor(target)) return false;

    ReentryGuard reentry;
    const bool canRun = QueryActionCanRunSeh(g_hostBase, action, target);
    const auto decision = MixPalette::EvaluateCommandDispatch(action, true, isQuery, canRun);
    if (decision.intercept) {
        if (enabledOut) *enabledOut = decision.queryEnabled;
        if (decision.executeAction) {
            ExecuteActionSeh(g_hostBase, decision.action, target);
            if (CspVerboseDiagnostics()) {
                char line[160];
                sprintf_s(line, "MixPaletteOptimize: unified %s routed to Color Mixing mini-canvas.",
                          ActionName(decision.action));
                CspIdleLog(line);
            }
        }
    }

    ReleaseNativeShared(target.modelSp);
    ReleaseNativeShared(target.viewSp);
    return decision.intercept;
}

CspProfileV2::MixPaletteBinding MakeLegacy515Binding() noexcept {
    CspProfileV2::MixPaletteBinding b{};
    b.present = true;
    b.rvaCtrlCreate            = static_cast<uint32_t>(RVA_MIX_CTRL_CREATE);
    b.rvaCtrlDtor              = static_cast<uint32_t>(RVA_MIX_CTRL_DTOR);
    b.rvaGetAtomId             = static_cast<uint32_t>(RVA_PWATOM_GET_ID);
    b.rvaCmdBlock1             = static_cast<uint32_t>(RVA_CMD_BLOCK1);
    b.rvaCmdBlock2             = static_cast<uint32_t>(RVA_CMD_BLOCK2);
    b.rvaCtrlLockModel         = static_cast<uint32_t>(RVA_MIX_CTRL_LOCK_MODEL);
    b.rvaModelGetDoc           = static_cast<uint32_t>(RVA_MIX_MODEL_GET_DOC);
    b.rvaModelCanUndo          = static_cast<uint32_t>(RVA_MIX_MODEL_CAN_UNDO);
    b.rvaModelUndo             = static_cast<uint32_t>(RVA_MIX_MODEL_UNDO);
    b.rvaModelCanRedo          = static_cast<uint32_t>(RVA_MIX_MODEL_CAN_REDO);
    b.rvaModelRedo             = static_cast<uint32_t>(RVA_MIX_MODEL_REDO);
    b.rvaModelCanClear         = static_cast<uint32_t>(RVA_MIX_MODEL_CAN_CLEAR);
    b.rvaModelClear            = static_cast<uint32_t>(RVA_MIX_MODEL_CLEAR);
    b.rvaDocCanFill            = static_cast<uint32_t>(RVA_DOC_CAN_FILL);
    b.rvaDocFill               = static_cast<uint32_t>(RVA_DOC_FILL);
    b.rvaViewCanZoomIn         = static_cast<uint32_t>(RVA_MIX_VIEW_CAN_ZOOM_IN);
    b.rvaViewZoomIn            = static_cast<uint32_t>(RVA_MIX_VIEW_ZOOM_IN);
    b.rvaViewCanZoomOut        = static_cast<uint32_t>(RVA_MIX_VIEW_CAN_ZOOM_OUT);
    b.rvaViewZoomOut           = static_cast<uint32_t>(RVA_MIX_VIEW_ZOOM_OUT);
    b.rvaViewCanDefaultSize    = static_cast<uint32_t>(RVA_MIX_VIEW_CAN_DEFAULT_SIZE);
    b.rvaViewDefaultSize       = static_cast<uint32_t>(RVA_MIX_VIEW_DEFAULT_SIZE);
    b.rvaPwViewIsVisible       = static_cast<uint32_t>(RVA_PWVIEW_IS_VISIBLE);
    b.rvaPwViewGetRect         = static_cast<uint32_t>(RVA_PWVIEW_GET_RECT);
    b.rvaPwViewConvertPtFromSc = static_cast<uint32_t>(RVA_PWVIEW_CONVERT_PT_FROM_SC);
    b.rvaPwViewConvertRectToSc = static_cast<uint32_t>(RVA_PWVIEW_CONVERT_RECT_TO_SC);
    b.rvaPwViewGetWindow       = static_cast<uint32_t>(RVA_PWVIEW_GET_WINDOW);
    b.rvaMainMixCtrlGlobal     = static_cast<uint32_t>(RVA_GLOBAL_MAIN_MIX_CTRL);
    b.rvaAtomUndo              = static_cast<uint32_t>(RVA_ATOM_UNDO);
    b.rvaAtomRedo              = static_cast<uint32_t>(RVA_ATOM_REDO);
    b.rvaAtomClear             = static_cast<uint32_t>(RVA_ATOM_CLEAR);
    b.rvaAtomEditPaint         = static_cast<uint32_t>(RVA_ATOM_EDIT_PAINT);
    b.rvaAtomViewZoomIn        = static_cast<uint32_t>(RVA_ATOM_VIEW_ZOOM_IN);
    b.rvaAtomViewZoomIn2       = static_cast<uint32_t>(RVA_ATOM_VIEW_ZOOM_IN2);
    b.rvaAtomViewZoomOut       = static_cast<uint32_t>(RVA_ATOM_VIEW_ZOOM_OUT);
    b.rvaAtomViewZoomOut2      = static_cast<uint32_t>(RVA_ATOM_VIEW_ZOOM_OUT2);
    b.rvaAtomViewReset         = static_cast<uint32_t>(RVA_ATOM_VIEW_RESET);
    b.rvaAtomViewWholeSize     = static_cast<uint32_t>(RVA_ATOM_VIEW_WHOLE_SIZE);
    b.rvaAtomViewPixelSize     = static_cast<uint32_t>(RVA_ATOM_VIEW_PIXEL_SIZE);
    b.rvaAtomViewFitting       = static_cast<uint32_t>(RVA_ATOM_VIEW_FITTING);
    b.offMixModelDocPx         = static_cast<uint16_t>(OFF_MIX_MODEL_DOC_PX);
    return b;
}

} // namespace

void Prepare(const wchar_t* ini, bool supported) noexcept {
    g_supportedHost.store(supported, std::memory_order_release);
    const bool req = (!ini || !*ini) ? true : (GetPrivateProfileIntW(L"MixPalette", L"Enabled", 1, ini) != 0);
    g_requested.store(req, std::memory_order_release);
    g_enabled.store(supported && req, std::memory_order_release);
}

bool InitializeHooks(void* base, const CspProfileV2::MixPaletteBinding* binding) noexcept {
    using namespace CspProfileV2;
    if (!base) return false;
    if (g_hooksInstalled.load(std::memory_order_acquire)) return true;

    auto* host = static_cast<unsigned char*>(base);

    if (binding && binding->present) {
        const auto baseAddr = reinterpret_cast<uintptr_t>(host);
        uint8_t actCreate[32]{};
        uint8_t actDtor[32]{};
        if (VerifyGuardAndRead(baseAddr, binding->guardCtrlCreate, DefaultProcessMemReader, actCreate) != ModuleStatus::Ready ||
            VerifyGuardAndRead(baseAddr, binding->guardCtrlDtor, DefaultProcessMemReader, actDtor) != ModuleStatus::Ready ||
            VerifyGuards(baseAddr, binding->helperGuards, DefaultProcessMemReader) != ModuleStatus::Ready ||
            VerifyGuards(baseAddr, binding->dataRefGuards, DefaultProcessMemReader) != ModuleStatus::Ready) {
            CspIdleLog("MixPaletteOptimize: Profile v2 guard/DataRef mismatch; module disabled.");
            g_supportedHost.store(false, std::memory_order_release);
            g_enabled.store(false, std::memory_order_release);
            return false;
        }
        g_binding = *binding;
        g_hostBase = host;

        bool ok =
            InstallNativeHook(host + g_binding.rvaCtrlCreate, reinterpret_cast<void*>(HookMixCtrlCreate),
                              actCreate, binding->guardCtrlCreate.len, &g_origCreate) != nullptr &&
            InstallNativeHook(host + g_binding.rvaCtrlDtor, reinterpret_cast<void*>(HookMixCtrlDtor),
                              actDtor, binding->guardCtrlDtor.len, &g_origDtor) != nullptr;
        if (!ok) {
            CspIdleLog("MixPaletteOptimize: hook installation failed; feature disabled.");
            g_supportedHost.store(false, std::memory_order_release);
            g_enabled.store(false, std::memory_order_release);
            return false;
        }
        g_hooksInstalled.store(true, std::memory_order_release);
        g_supportedHost.store(true, std::memory_order_release);
        g_enabled.store(g_requested.load(std::memory_order_acquire), std::memory_order_release);
        char line[220];
        sprintf_s(line, "MixPaletteOptimize: initialized via Profile v2 (enabled=%d, 2 hooks + %zu helper + %zu DataRef guards).",
                  g_enabled.load(std::memory_order_acquire) ? 1 : 0,
                  binding->helperGuards.size(), binding->dataRefGuards.size());
        CspIdleLog(line);
        return true;
    }

    if (!g_supportedHost.load(std::memory_order_acquire)) return false;
    if (!CheckAllGuards(host)) {
        g_supportedHost.store(false, std::memory_order_release);
        g_enabled.store(false, std::memory_order_release);
        return false;
    }

    g_binding = MakeLegacy515Binding();
    g_hostBase = host;

    bool ok =
        InstallNativeHook(host + RVA_MIX_CTRL_CREATE, reinterpret_cast<void*>(HookMixCtrlCreate),
                          GUARD_MIX_CTRL_CREATE, sizeof(GUARD_MIX_CTRL_CREATE), &g_origCreate) != nullptr &&
        InstallNativeHook(host + RVA_MIX_CTRL_DTOR, reinterpret_cast<void*>(HookMixCtrlDtor),
                          GUARD_MIX_CTRL_DTOR, sizeof(GUARD_MIX_CTRL_DTOR), &g_origDtor) != nullptr;

    if (!ok) {
        CspIdleLog("MixPaletteOptimize: hook installation failed; feature disabled.");
        g_supportedHost.store(false, std::memory_order_release);
        g_enabled.store(false, std::memory_order_release);
        return false;
    }

    g_hooksInstalled.store(true, std::memory_order_release);
    g_enabled.store(g_requested.load(std::memory_order_acquire), std::memory_order_release);

    char line[192];
    sprintf_s(line, "MixPaletteOptimize: initialized (enabled=%d, 2 lifecycle hooks + central command router bridge).",
              g_enabled.load(std::memory_order_acquire) ? 1 : 0);
    CspIdleLog(line);
    return true;
}

bool InitializeHooks(void* base) noexcept {
    return InitializeHooks(base, nullptr);
}

bool Available() noexcept {
    return g_supportedHost.load(std::memory_order_acquire) && g_hooksInstalled.load(std::memory_order_acquire);
}

bool Requested() noexcept {
    return g_requested.load(std::memory_order_acquire);
}

bool Active() noexcept {
    return Available() && g_enabled.load(std::memory_order_acquire);
}

bool SetEnabled(bool enabled) noexcept {
    if (!Available()) return false;
    g_enabled.store(enabled, std::memory_order_release);
    char line[128];
    sprintf_s(line, "MixPaletteOptimize: live enabled -> %d", enabled ? 1 : 0);
    CspIdleLog(line);
    return true;
}

void CommitPreference(bool enabled) noexcept {
    g_requested.store(enabled, std::memory_order_release);
}

bool TryHandleExecute(std::uint32_t commandAtomId) noexcept {
    return HandleCommandCommon(commandAtomId, false, nullptr);
}

bool TryHandleDispatch(std::uint32_t commandAtomId, bool isQuery, bool* enabledOut) noexcept {
    return HandleCommandCommon(commandAtomId, isQuery, enabledOut);
}

void Shutdown() noexcept {
    g_enabled.store(false, std::memory_order_release);
    g_hooksInstalled.store(false, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(g_registryMutex);
        g_registry.Clear();
    }
    {
        std::lock_guard<std::mutex> lock(g_atomMutex);
        g_atomsResolved = false;
        g_atoms = MixPalette::CommandAtomIds{};
    }
}

} // namespace MixPaletteModule
