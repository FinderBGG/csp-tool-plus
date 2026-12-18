#pragma once
/*
 * TonalPatchSlot.h — Clean-Room Reversible Byte & Data Patch Helpers for Tonal Hooks
 *
 * All writes use CspPlusHooks::VirtualProtectCompat (packed-host safe) and verify
 * exact expected instruction prefixes before mutating any byte.
 */

#include "CspPlusCoreApi.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace TonalHooks
{

// Host PWEvent stores its uint32_t event type at offset +0x08 (verified on CSP 5.x & UDM 4.0.5).
struct alignas(8) SyntheticTimerEvent
{
    uintptr_t reserved = 0;
    uint32_t  eventType = 0;
};
static_assert(offsetof(SyntheticTimerEvent, eventType) == 8, "PWEvent type offset must be +0x08");

struct ReversibleBytePatch
{
    uint8_t* addr = nullptr;
    size_t   len = 0;
    uint8_t  origBytes[16]{};
    uint8_t  fastBytes[16]{};
    bool     prepared = false;
    bool     applied = false;

    void Reset() noexcept
    {
        addr = nullptr;
        len = 0;
        prepared = false;
        applied = false;
    }

    bool Prepare(void* targetAddr, const uint8_t* expectedPrefix, size_t prefixLen,
        const uint8_t* patchBytes, size_t patchLen) noexcept
    {
        Reset();
        if (!targetAddr || !patchBytes || patchLen == 0 || patchLen > sizeof(origBytes) || prefixLen > patchLen)
            return false;
        if (!CspPlus::CspPlusHooks::SafeRead(reinterpret_cast<uintptr_t>(targetAddr), origBytes, patchLen))
            return false;
        if (expectedPrefix && prefixLen > 0 && std::memcmp(origBytes, expectedPrefix, prefixLen) != 0)
            return false;
        addr = static_cast<uint8_t*>(targetAddr);
        len = patchLen;
        std::memcpy(fastBytes, patchBytes, patchLen);
        prepared = true;
        applied = false;
        return true;
    }

    bool Apply(bool enable) noexcept
    {
        if (!prepared || !addr || len == 0)
            return false;
        if (applied == enable)
            return true;

        uint8_t current[16]{};
        if (!CspPlus::CspPlusHooks::SafeRead(reinterpret_cast<uintptr_t>(addr), current, len))
            return false;
        const uint8_t* expected = enable ? origBytes : fastBytes;
        const uint8_t* target = enable ? fastBytes : origBytes;
        if (std::memcmp(current, expected, len) != 0)
            return false;

        DWORD oldProt = 0;
        if (!CspPlus::CspPlusHooks::VirtualProtectCompat(addr, len, PAGE_EXECUTE_READWRITE, &oldProt))
            return false;
        std::memcpy(addr, target, len);
        ::FlushInstructionCache(::GetCurrentProcess(), addr, len);
        DWORD ignored = 0;
        CspPlus::CspPlusHooks::VirtualProtectCompat(addr, len, oldProt, &ignored);
        applied = enable;
        return true;
    }
};

struct ReversibleDataU32Patch
{
    uint32_t* addr = nullptr;
    uint32_t  origVal = 0;
    uint32_t  fastVal = 0;
    bool      prepared = false;
    bool      applied = false;

    void Reset() noexcept
    {
        addr = nullptr;
        origVal = 0;
        fastVal = 0;
        prepared = false;
        applied = false;
    }

    bool Prepare(uint32_t* target, uint32_t expectedOrig, uint32_t fastValue) noexcept
    {
        Reset();
        if (!target)
            return false;
        uint32_t cur = 0;
        if (!CspPlus::CspPlusHooks::SafeRead(reinterpret_cast<uintptr_t>(target), &cur, sizeof(cur)))
            return false;
        if (cur != expectedOrig && cur != fastValue)
            return false;
        addr = target;
        origVal = expectedOrig;
        fastVal = fastValue;
        prepared = true;
        applied = (cur == fastValue);
        return true;
    }

    bool Apply(bool enable) noexcept
    {
        if (!prepared || !addr)
            return false;
        if (applied == enable)
            return true;
        const uint32_t expected = enable ? origVal : fastVal;
        const uint32_t desired = enable ? fastVal : origVal;
        if (*addr != expected)
            return false;
        *addr = desired;
        applied = enable;
        return true;
    }
};

// Standard 6-byte x64 replacement for `8b 15 xx xx xx xx` (`mov edx, [rip+disp32]`) -> `mov edx, 1; nop`.
inline constexpr uint8_t kMovEdxRipPrefix[2] = {0x8Bu, 0x15u};
inline constexpr uint8_t kMovEdx1Nop6[6]     = {0xBAu, 0x01u, 0x00u, 0x00u, 0x00u, 0x90u};
inline constexpr uint8_t kNop6[6]            = {0x90u, 0x90u, 0x90u, 0x90u, 0x90u, 0x90u};
inline constexpr uint8_t kJgeRel32Prefix[2]  = {0x0Fu, 0x8Du};

inline bool PrepareMovEdx1msPatch(ReversibleBytePatch& slot, void* targetAddr) noexcept
{
    return slot.Prepare(targetAddr, kMovEdxRipPrefix, sizeof(kMovEdxRipPrefix), kMovEdx1Nop6, sizeof(kMovEdx1Nop6));
}

// Safely decode `mov ecx, dword ptr [rip + disp32]` (`8b 0d xx xx xx xx`) to resolve a writable .data global.
inline uint32_t* FindRipMovEcxU32Target(const uint8_t* scanStart, size_t scanLen) noexcept
{
    if (!scanStart || scanLen < 6)
        return nullptr;
    uint8_t buf[64]{};
    const size_t clamped = scanLen < sizeof(buf) ? scanLen : sizeof(buf);
    if (!CspPlus::CspPlusHooks::SafeRead(reinterpret_cast<uintptr_t>(scanStart), buf, clamped))
        return nullptr;
    for (size_t i = 0; i + 6 <= clamped; ++i)
    {
        if (buf[i] == 0x8Bu && buf[i + 1] == 0x0Du)
        {
            int32_t disp = 0;
            std::memcpy(&disp, buf + i + 2, sizeof(disp));
            const uintptr_t nextIp = reinterpret_cast<uintptr_t>(scanStart + i + 6);
            const uintptr_t target = static_cast<uintptr_t>(static_cast<intptr_t>(nextIp) + disp);
            if (CspPlus::CspPlusHooks::IsPtrValid(target, sizeof(uint32_t)))
                return reinterpret_cast<uint32_t*>(target);
        }
    }
    return nullptr;
}

// Locate the unique 50ms timer-load instruction (`8b 15 xx xx xx xx 48 8d 4c 24 20 e8`, [rip+disp]==50)
// within [anchor - backWindow, anchor). Fail-closed (returns nullptr) if 0 or >1 matches.
inline void* FindUnique50msTimerNearAnchor(const void* anchor, size_t backWindow) noexcept
{
    if (!anchor || backWindow < 16 || backWindow > 0x1000u)
        return nullptr;
    const uintptr_t anchorAddr = reinterpret_cast<uintptr_t>(anchor);
    if (anchorAddr <= backWindow)
        return nullptr;
    const uintptr_t startAddr = anchorAddr - backWindow;
    uint8_t buf[0x1000]{};
    if (!CspPlus::CspPlusHooks::SafeRead(startAddr, buf, backWindow))
        return nullptr;

    void* match = nullptr;
    for (size_t i = 0; i + 12 <= backWindow; ++i)
    {
        if (buf[i] != 0x8Bu || buf[i + 1] != 0x15u)
            continue;
        if (buf[i + 6] != 0x48u || buf[i + 7] != 0x8Du || buf[i + 8] != 0x4Cu ||
            buf[i + 9] != 0x24u || buf[i + 10] != 0x20u || buf[i + 11] != 0xE8u)
            continue;
        int32_t disp = 0;
        std::memcpy(&disp, buf + i + 2, sizeof(disp));
        const uintptr_t nextIp = startAddr + i + 6u;
        const uintptr_t dataAddr = static_cast<uintptr_t>(static_cast<intptr_t>(nextIp) + disp);
        uint32_t val = 0;
        if (!CspPlus::CspPlusHooks::SafeRead(dataAddr, &val, sizeof(val)) || val != 50u)
            continue;
        if (match != nullptr)
            return nullptr; // ambiguous -> fail closed
        match = reinterpret_cast<void*>(startAddr + i);
    }
    return match;
}

// Locate the unique 200ms delay-load instruction (`8b 15 xx xx xx xx`, [rip+disp]==200)
// within [windowStart, windowStart + windowLen). Fail-closed (returns nullptr) if 0 or >1 matches.
inline void* FindUnique200msDelayInWindow(const void* windowStart, size_t windowLen) noexcept
{
    if (!windowStart || windowLen < 6 || windowLen > 0x1000u)
        return nullptr;
    const uintptr_t startAddr = reinterpret_cast<uintptr_t>(windowStart);
    uint8_t buf[0x1000]{};
    if (!CspPlus::CspPlusHooks::SafeRead(startAddr, buf, windowLen))
        return nullptr;

    void* match = nullptr;
    for (size_t i = 0; i + 6 <= windowLen; ++i)
    {
        if (buf[i] != 0x8Bu || buf[i + 1] != 0x15u)
            continue;
        int32_t disp = 0;
        std::memcpy(&disp, buf + i + 2, sizeof(disp));
        const uintptr_t nextIp = startAddr + i + 6u;
        const uintptr_t dataAddr = static_cast<uintptr_t>(static_cast<intptr_t>(nextIp) + disp);
        uint32_t val = 0;
        if (!CspPlus::CspPlusHooks::SafeRead(dataAddr, &val, sizeof(val)) || val != 200u)
            continue;
        if (match != nullptr)
            return nullptr; // ambiguous -> fail closed
        match = reinterpret_cast<void*>(startAddr + i);
    }
    return match;
}

} // namespace TonalHooks
