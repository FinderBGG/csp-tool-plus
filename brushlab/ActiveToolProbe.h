#pragma once
#include "BrushHostProfileV2.h"
#include <windows.h>
#include <atomic>
#include <cstdint>

namespace BrushLabActiveTool {

// Zero-hook, read-only, owner-thread active tool probe for CLIP STUDIO PAINT.
// Reads the signature-backed global pointer chain:
//   AppHostGlobal -> [0] URApplication -> [+0x840] PWToolManager
//   -> effective PWToolOperation* matching PWToolManager::slot[7] priority:
//      1) *(uint32_t*)(tm + 0x350) != 0 ? *(void**)(tm + 0x340) (temp modifier override, e.g. Space/Alt)
//      2) *(uint32_t*)(tm + 0x1c0) != 0 ? *(void**)(tm + 0x80)  (secondary / tail-eraser / toggled tool)
//      3) *(void**)(tm + 0x70)                                   (primary selected tool)
// Every non-brush tool (Liquify, Lasso, SelectArea, Move, Transform, Hand, Zoom,
// Fill, Gradient, Eyedropper, Text, Ruler, etc.) has a distinct vtable outside the
// 3-class PWBrushTool hierarchy (PWBrushTool, PWBrushTrackingTool, PWCopyStampTool).
//
// Thread safety:
// - ProbeOnOwnerThread / RefreshOnOwnerThread MUST only be called on CSP's UI owner thread.
// - CachedIsBrush() is wait-free (single atomic load) and safe from WH_MOUSE_LL / worker threads.
// - Fails open (returns true) if hostBase is unset or any pointer/vtable validation fails.

struct Sample {
    bool valid = false;
    bool isBrush = true;
    uint32_t toolVtableRva = 0;
};

namespace Detail {

inline bool IsPlausibleUserAddress(uintptr_t addr, uintptr_t alignMask) noexcept {
    return addr >= 0x10000u && (addr >> 47) == 0u && (addr & alignMask) == 0u;
}

inline bool ReadHostU64(uintptr_t addr, uint64_t& out) noexcept {
    if (!IsPlausibleUserAddress(addr, 7u)) return false;
    __try {
        out = *reinterpret_cast<const uint64_t*>(addr);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline bool ReadHostU32(uintptr_t addr, uint32_t& out) noexcept {
    if (!IsPlausibleUserAddress(addr, 3u)) return false;
    __try {
        out = *reinterpret_cast<const uint32_t*>(addr);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline std::atomic<bool> cachedIsBrush{true};
inline std::atomic<bool> cachedValid{false};
inline std::atomic<uint32_t> cachedToolVtableRva{0};

} // namespace Detail

inline bool IsBrushToolVtableRva(uint32_t vtRva) noexcept {
    const auto& t = BrushLabProfileV2::Active().tool;
    return vtRva == t.BrushToolVtable ||
           vtRva == t.BrushTrackingToolVtable ||
           vtRva == t.CopyStampToolVtable;
}

inline Sample ProbeOnOwnerThread(uintptr_t hostBase) noexcept {
    Sample out{};
    if (!hostBase) return out;
    const auto& prof = BrushLabProfileV2::Active();

    uint64_t appHost = 0;
    if (!Detail::ReadHostU64(hostBase + prof.tool.AppHostGlobal, appHost) || !appHost) return out;

    uint64_t app = 0;
    if (!Detail::ReadHostU64(static_cast<uintptr_t>(appHost), app) || !app) return out;

    uint64_t appVt = 0;
    if (!Detail::ReadHostU64(static_cast<uintptr_t>(app), appVt) ||
        appVt != hostBase + prof.tool.URApplicationVtable) return out;

    const bool isUdm = (prof.hostFamily == CspProfileV2::HostFamily::UdmPro ||
                        prof.hostFamily == CspProfileV2::HostFamily::UdmEx);
    uint64_t tm = 0;
    uint64_t tmVt = 0;
    const uintptr_t expectedTmVt = hostBase + prof.tool.ToolManagerVtable;
    if (isUdm) {
        if (!Detail::ReadHostU64(static_cast<uintptr_t>(app) + 0x7f8u, tm) || !tm ||
            !Detail::ReadHostU64(static_cast<uintptr_t>(tm), tmVt) || tmVt != expectedTmVt) {
            tm = 0; tmVt = 0;
            if (!Detail::ReadHostU64(static_cast<uintptr_t>(app) + 0x808u, tm) || !tm ||
                !Detail::ReadHostU64(static_cast<uintptr_t>(tm), tmVt) || tmVt != expectedTmVt) {
                return out;
            }
        }
    } else {
        if (!Detail::ReadHostU64(static_cast<uintptr_t>(app) + 0x840u, tm) || !tm) return out;
        if (!Detail::ReadHostU64(static_cast<uintptr_t>(tm), tmVt) || tmVt != expectedTmVt) return out;
    }

    const size_t overrideFlagOff  = isUdm ? 0x310u : 0x350u;
    const size_t overrideToolOff  = isUdm ? 0x300u : 0x340u;
    const size_t secondaryFlagOff = isUdm ? 0x1a8u : 0x1c0u;
    const size_t secondaryToolOff = isUdm ? 0x70u  : 0x80u;
    const size_t primaryToolOff   = isUdm ? 0x60u  : 0x70u;

    uint32_t overrideFlag = 0;
    uint32_t secondaryFlag = 0;
    uint64_t tool = 0;
    if (Detail::ReadHostU32(static_cast<uintptr_t>(tm) + overrideFlagOff, overrideFlag) && overrideFlag != 0u) {
        Detail::ReadHostU64(static_cast<uintptr_t>(tm) + overrideToolOff, tool);
    } else if (Detail::ReadHostU32(static_cast<uintptr_t>(tm) + secondaryFlagOff, secondaryFlag) && secondaryFlag != 0u) {
        Detail::ReadHostU64(static_cast<uintptr_t>(tm) + secondaryToolOff, tool);
    } else {
        Detail::ReadHostU64(static_cast<uintptr_t>(tm) + primaryToolOff, tool);
    }
    if (!tool) Detail::ReadHostU64(static_cast<uintptr_t>(tm) + primaryToolOff, tool);
    if (!tool) return out;

    uint64_t toolVt = 0;
    if (!Detail::ReadHostU64(static_cast<uintptr_t>(tool), toolVt)) return out;
    if (toolVt < hostBase + prof.rdataBegin ||
        toolVt >= hostBase + prof.rdataEnd) return out;

    const uint32_t vtRva = static_cast<uint32_t>(toolVt - hostBase);
    out.valid = true;
    out.toolVtableRva = vtRva;
    out.isBrush = IsBrushToolVtableRva(vtRva);
    return out;
}

inline bool RefreshOnOwnerThread(uintptr_t hostBase, bool* transitionedToNonBrush = nullptr) noexcept {
    const Sample sample = ProbeOnOwnerThread(hostBase);
    const bool prev = Detail::cachedIsBrush.exchange(sample.isBrush, std::memory_order_acq_rel);
    Detail::cachedValid.store(sample.valid, std::memory_order_release);
    Detail::cachedToolVtableRva.store(sample.toolVtableRva, std::memory_order_release);
    if (transitionedToNonBrush) *transitionedToNonBrush = (prev && !sample.isBrush);
    return sample.isBrush;
}

inline bool CachedIsBrush() noexcept {
    return Detail::cachedIsBrush.load(std::memory_order_acquire);
}

inline uint32_t CachedToolVtableRva() noexcept {
    return Detail::cachedToolVtableRva.load(std::memory_order_acquire);
}

inline void ResetToDefault() noexcept {
    Detail::cachedIsBrush.store(true, std::memory_order_release);
    Detail::cachedValid.store(false, std::memory_order_release);
    Detail::cachedToolVtableRva.store(0u, std::memory_order_release);
}

} // namespace BrushLabActiveTool
