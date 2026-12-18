#pragma once
// Host RVAs and 16-byte entry guards for Phase 2.3 VRAM Host Integration
// (4-barrier tile coherence closure + stroke-end flushes + read-only tip source reader).
// All addresses and entry guards are sourced from generated BrushHostAddressProfile.h.

#include "BrushHostProfileV2.h"
#include <windows.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace BrushLabVramProfile {

using Guard = BrushHostProfile::Vram::EntryGuard;

// 13 hooked barrier & stroke-end functions (verified MinHook-safe 5-9B patch boundaries).
// Note: Stroke::ReleaseResources is owned by BrushLabNativeStroke (MouseBridge)
// and internally calls StrokeEngine::FlushFinish, so hooking FlushFinish covers
// 100% of stroke-end paths with ZERO hook collision!
inline constexpr uintptr_t RvaPinForRead              = BrushHostProfile::Vram::PinForRead;              // B1: void*(void* bh, int32_t mode)
inline constexpr uintptr_t RvaPinForWrite             = BrushHostProfile::Vram::PinForWrite;             // B4: void*(void* bh, void* pool)
inline constexpr uintptr_t RvaTileRecordCopyFrom      = BrushHostProfile::Vram::TileRecordCopyFrom;      // B2: uintptr_t(void* dstTr, void* srcTr, int32_t copyDirty)
inline constexpr uintptr_t RvaTileRecordMoveFrom      = BrushHostProfile::Vram::TileRecordMoveFrom;      // B2: uintptr_t(void* dstTr, void* srcTr)
inline constexpr uintptr_t RvaBlockCompress           = BrushHostProfile::Vram::BlockCompress;           // B3: void(void* bh, int32_t mode)
inline constexpr uintptr_t RvaBlockEvictRaw           = BrushHostProfile::Vram::BlockEvictRaw;           // B3: void(void* bh)
inline constexpr uintptr_t RvaBlockBgCompress         = BrushHostProfile::Vram::BlockBgCompress;         // B3: void(void* a, void* list)
inline constexpr uintptr_t RvaTileRecordDtor          = BrushHostProfile::Vram::TileRecordDtor;          // B3: void(void* tr)
inline constexpr uintptr_t RvaTileRecordCompactOrFree = BrushHostProfile::Vram::TileRecordCompactOrFree; // B3: uintptr_t(void* tr)
inline constexpr uintptr_t RvaTileRecordClear         = BrushHostProfile::Vram::TileRecordClear;         // B3: uintptr_t(void* tr)
inline constexpr uintptr_t RvaTileRecordResetBlock    = BrushHostProfile::Vram::TileRecordResetBlock;    // B3: void(void* tr)
inline constexpr uintptr_t RvaBlockSerialize          = BrushHostProfile::Vram::BlockSerialize;          // B4: void(void* stream, void* bh)
inline constexpr uintptr_t RvaStrokeFlushFinish       = BrushHostProfile::Vram::StrokeFlushFinish;       // End: void(void* self, void* rect, int32_t flag)
inline constexpr uintptr_t RvaRenderDab               = BrushHostProfile::Vram::RenderDab;               // Dab: void(void* ctx, const void* pt, const void* clip, double r, ...)
inline constexpr uintptr_t RvaHookAxis                = BrushHostProfile::Vram::HookAxis;                // Mode B: void(void* ctx, double sx, double sy, int32_t w, int32_t h)
inline constexpr uintptr_t RvaHookQuad                = BrushHostProfile::Vram::HookQuad;                // Mode B: void(void* ctx, const void* pts, int32_t mode)

// Direct-call (unhooked) host functions used on host threads only (NEVER GPU worker!)
inline constexpr uintptr_t RvaBlockUnpin              = BrushHostProfile::Vram::BlockUnpin;              // void(void* bh)
inline constexpr uintptr_t RvaReaderConstruct         = BrushHostProfile::Vram::ReaderConstruct;         // void*(void* reader, void* image)
inline constexpr uintptr_t RvaReaderBegin             = BrushHostProfile::Vram::ReaderBegin;             // int(void* reader, int mode)
inline constexpr uintptr_t RvaReaderSeek              = BrushHostProfile::Vram::ReaderSeek;              // int(void* reader, int x, int y)
inline constexpr uintptr_t RvaReaderDestroy           = BrushHostProfile::Vram::ReaderDestroy;           // void(void* reader)

inline constexpr auto& HookGuards        = BrushHostProfile::Vram::HookGuards;
inline constexpr auto& DirectCallGuards  = BrushHostProfile::Vram::DirectCallGuards;
inline constexpr auto& ChainedHookGuards = BrushHostProfile::Vram::ChainedHookGuards;

inline bool MatchGuard(uintptr_t hostBase, const Guard& g) noexcept {
    __try {
        return std::memcmp(reinterpret_cast<const void*>(hostBase + g.rva), g.bytes.data(), g.bytes.size()) == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Chained hooks (HookAxis / HookQuad) may already carry a 5-byte E9 rel32 MinHook jump
// installed by CSPMOD.dll before CSP_BrushLab.dll loads. Accept either full 16B match
// or (byte[0] == 0xE9 && bytes[5..15] match).
inline bool MatchChainedGuard(uintptr_t hostBase, const Guard& g) noexcept {
    __try {
        const auto* p = reinterpret_cast<const uint8_t*>(hostBase + g.rva);
        if (std::memcmp(p, g.bytes.data(), g.bytes.size()) == 0) return true;
        return p[0] == 0xE9u && std::memcmp(p + 5, g.bytes.data() + 5, g.bytes.size() - 5) == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline bool VerifyAll(uintptr_t hostBase) noexcept {
    if (!hostBase) return false;
    if (BrushLabProfileV2::Active().source != CspProfileV2::ProfileSource::Builtin) {
        return BrushLabProfileV2::VerifyVramGuards(hostBase);
    }
    for (const auto& g : HookGuards) {
        if (!MatchGuard(hostBase, g)) return false;
    }
    for (const auto& g : DirectCallGuards) {
        if (!MatchGuard(hostBase, g)) return false;
    }
    return true;
}

inline bool VerifyDab2DHooks(uintptr_t hostBase) noexcept {
    if (!hostBase) return false;
    if (BrushLabProfileV2::Active().source != CspProfileV2::ProfileSource::Builtin) {
        return BrushLabProfileV2::VerifyVramDab2DGuards(hostBase);
    }
    for (const auto& g : ChainedHookGuards) {
        if (!MatchChainedGuard(hostBase, g)) return false;
    }
    return true;
}

} // namespace BrushLabVramProfile
