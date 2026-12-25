#include "TonalSmoothModule.h"
#include "CspPlus.h"
#include "NativeBridge.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>

extern "C" BOOL WINAPI CspVirtualProtect(LPVOID, SIZE_T, DWORD, PDWORD);

namespace TonalSmoothModule {
namespace {

struct PeSectionView {
    const uint8_t* ptr = nullptr;
    uint32_t       va  = 0;
    uint32_t       sz  = 0;
};

struct PeImageView {
    const uint8_t* base = nullptr;
    uint32_t       imageSize = 0;
    PeSectionView  text{};
    PeSectionView  rdata{};
    PeSectionView  data{};

    bool Parse(const uint8_t* imgBase) noexcept {
        if (!imgBase) return false;
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(imgBase);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(imgBase + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
        base = imgBase;
        imageSize = nt->OptionalHeader.SizeOfImage;
        const auto* sec = IMAGE_FIRST_SECTION(nt);
        for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
            char name[9]{};
            std::memcpy(name, sec->Name, 8);
            const uint32_t vsz = sec->Misc.VirtualSize ? sec->Misc.VirtualSize : sec->SizeOfRawData;
            PeSectionView v{ imgBase + sec->VirtualAddress, sec->VirtualAddress, vsz };
            if (std::strcmp(name, ".text") == 0) text = v;
            else if (std::strcmp(name, ".rdata") == 0) rdata = v;
            else if (std::strcmp(name, ".data") == 0) data = v;
        }
        return text.ptr && rdata.ptr && data.ptr;
    }

    bool InCode(const uint8_t* p) const noexcept {
        if (!p || !text.ptr) return false;
        const uintptr_t a = reinterpret_cast<uintptr_t>(p);
        const uintptr_t b = reinterpret_cast<uintptr_t>(text.ptr);
        return a >= b && a < b + text.sz;
    }

    bool InData(uint32_t rva, uint32_t len = 4) const noexcept {
        return data.ptr && rva >= data.va && rva + len <= data.va + data.sz;
    }

    uint32_t RvaOf(const uint8_t* p) const noexcept {
        return static_cast<uint32_t>(p - base);
    }
};

static const uint8_t* FindBytes(const uint8_t* hay, size_t hayLen, const uint8_t* pat, size_t patLen) noexcept {
    if (!hay || !pat || patLen == 0 || hayLen < patLen) return nullptr;
    const uint8_t first = pat[0];
    const size_t limit = hayLen - patLen;
    for (size_t i = 0; i <= limit; ) {
        const auto* p = static_cast<const uint8_t*>(std::memchr(hay + i, first, limit - i + 1));
        if (!p) return nullptr;
        if (std::memcmp(p, pat, patLen) == 0) return p;
        i = static_cast<size_t>(p - hay) + 1;
    }
    return nullptr;
}

static const uint8_t* RFindBytes(const uint8_t* hay, size_t hayLen, const uint8_t* pat, size_t patLen) noexcept {
    if (!hay || !pat || patLen == 0 || hayLen < patLen) return nullptr;
    for (size_t i = hayLen - patLen + 1; i > 0; --i) {
        if (std::memcmp(hay + (i - 1), pat, patLen) == 0) return hay + (i - 1);
    }
    return nullptr;
}

static uint32_t DecodeRel32Target(const PeImageView& pe, const uint8_t* dispPtr, size_t nextOffFromDisp) noexcept {
    int32_t disp = 0;
    std::memcpy(&disp, dispPtr, 4);
    const int64_t nextRva = static_cast<int64_t>(pe.RvaOf(dispPtr)) + static_cast<int64_t>(nextOffFromDisp);
    const int64_t target = nextRva + static_cast<int64_t>(disp);
    if (target < 0 || target >= static_cast<int64_t>(pe.imageSize)) return 0;
    return static_cast<uint32_t>(target);
}

static void** FindVtableByRtti(const PeImageView& pe, const char* rttiName) noexcept {
    if (!rttiName || !pe.data.ptr || !pe.rdata.ptr) return nullptr;
    const size_t nameLen = std::strlen(rttiName) + 1;
    const uint8_t* nameHit = FindBytes(pe.data.ptr, pe.data.sz, reinterpret_cast<const uint8_t*>(rttiName), nameLen);
    if (!nameHit) return nullptr;
    const uint32_t nameRva = pe.RvaOf(nameHit);
    if (nameRva < 0x10u) return nullptr;
    const uint32_t tdRva = nameRva - 0x10u;

    const uint8_t* rd = pe.rdata.ptr;
    const size_t rdSz = pe.rdata.sz;
    for (size_t off = 0; off + 0x14 <= rdSz; off += 4) {
        uint32_t sig = 0, o1 = 0, o2 = 0, td = 0;
        std::memcpy(&sig, rd + off + 0x00, 4);
        std::memcpy(&o1,  rd + off + 0x04, 4);
        std::memcpy(&o2,  rd + off + 0x08, 4);
        std::memcpy(&td,  rd + off + 0x0c, 4);
        if (sig != 1u || o1 != 0u || o2 != 0u || td != tdRva) continue;

        const uint64_t colVa = reinterpret_cast<uint64_t>(rd + off);
        const uint8_t* ptrHit = FindBytes(rd, rdSz, reinterpret_cast<const uint8_t*>(&colVa), sizeof(colVa));
        if (!ptrHit) continue;
        const size_t ptrOff = static_cast<size_t>(ptrHit - rd);
        if (ptrOff + 8 + 4 * 8 > rdSz) continue;
        auto** vt = reinterpret_cast<void**>(const_cast<uint8_t*>(ptrHit + 8));
        if (pe.InCode(static_cast<const uint8_t*>(vt[0]))) return vt;
    }
    return nullptr;
}

static bool ReadU32FromPe(const PeImageView& pe, uint32_t rva, uint32_t& out) noexcept {
    if (rva + 4 > pe.imageSize) return false;
    std::memcpy(&out, pe.base + rva, 4);
    return true;
}

// ============================================================================
// Runtime state & hooks
// ============================================================================
struct BytePatchSlot {
    uint8_t* addr = nullptr;
    uint8_t  origByte = 0;
    uint8_t  fastByte = 1;
    bool     applied = false;
};

static unsigned char* g_hostBase = nullptr;
static std::wstring   g_iniPath;
static ResolvedTargets g_targets{};
static std::atomic<bool> g_available{false};
static std::atomic<bool> g_requested{true};
static std::atomic<bool> g_enabled{true};
static std::atomic<bool> g_shuttingDown{false};

// DirectLevels state
static uint32_t* g_levelsDelayPtr = nullptr;
static uint32_t  g_levelsDelayOrig = 200u;
static bool      g_levelsDelayPatched = false;

using DirectLevelsFn = int64_t(*)(void* work, void* event);
using GetEventTypeFn = uint32_t(*)(void* event);
using GetAtomIdFn    = uint32_t(*)(void* globalAtom);
using IsTimerEventFn = int(*)(uint32_t eventType);

static DirectLevelsFn g_origDirectLevels = nullptr;
static GetEventTypeFn g_getEventType = nullptr;
static GetAtomIdFn    g_getAtomId = nullptr;
static IsTimerEventFn g_isTimerEvent = nullptr;
static void*          g_levelsChangeAtomGlobal = nullptr;
static std::atomic<uint32_t> g_observedTimerEventType{0};

// DirectLevels 16ms frame pacing state (UI thread)
struct DirectLevelsThrottle {
    ULONGLONG lastFrameMs = 0;
    bool      hasFrame = false;
    bool      rendering = false;
};
static thread_local DirectLevelsThrottle tl_levelsThrottle{};

// 4 single-byte 50ms -> 1ms immediate patches (GradientMap x2 + ColorTransfer x2)
static BytePatchSlot g_immPatches[4]{};
static int g_immPatchCount = 0;

// Unified Adjustment Layer Modal Dispatcher + CanvasView 10ms -> 1ms path
using AdjLayerDispFn = int64_t(*)(void* a, void* b, int32_t c);
static AdjLayerDispFn g_origAdjLayerDisp = nullptr;
static thread_local int tl_adjLayerModalDepth = 0;

// UDM 4.0.5 3-arg CanvasView dispatch helper
using UdmCanvasDispatchFn = void(*)(void* viewShared, void* memberFn, void* duration);
static UdmCanvasDispatchFn g_origUdmCanvasDispatch = nullptr;

// CSP 5.0.x / 5.1.x 4-arg CanvasView dispatch helper (rect in r8, duration in r9)
using CspCanvasDispatch4Fn = void(*)(void* viewShared, void* memberFn, void* rect, void* duration);
static CspCanvasDispatch4Fn g_origCspCanvasDispatch4 = nullptr;

// CSP 5.2+ PWCanvasView vtable slot hook
using CspCanvasRequestV4Fn = void(*)(void* view, void* rect, void* duration, int32_t resetMode);
static void**               g_cspCanvasVtableSlot = nullptr;
static CspCanvasRequestV4Fn g_origCspCanvasRequestV4 = nullptr;

// ============================================================================
// Reversible 1-byte immediate patch helper (x86-64 atomic single-byte write)
// ============================================================================
static bool ApplySingleBytePatch(BytePatchSlot& slot, bool enable) noexcept {
    if (!slot.addr) return false;
    const uint8_t expected = enable ? slot.origByte : slot.fastByte;
    const uint8_t target   = enable ? slot.fastByte : slot.origByte;
    if (slot.applied == enable) return true;
    if (*slot.addr != expected) return false;
    DWORD oldProt = 0;
    if (!CspVirtualProtect(slot.addr, 1, PAGE_EXECUTE_READWRITE, &oldProt)) return false;
    *slot.addr = target;
    FlushInstructionCache(GetCurrentProcess(), slot.addr, 1);
    DWORD ignored = 0;
    CspVirtualProtect(slot.addr, 1, oldProt, &ignored);
    slot.applied = enable;
    return true;
}

static bool ApplyLevelsDelayData(bool enable) noexcept {
    if (!g_levelsDelayPtr) return false;
    if (g_levelsDelayPatched == enable) return true;
    if (enable) {
        const uint32_t cur = *g_levelsDelayPtr;
        if (cur != g_levelsDelayOrig && cur != 0u) return false;
        *g_levelsDelayPtr = 0u;
        g_levelsDelayPatched = true;
    } else {
        if (*g_levelsDelayPtr == 0u) {
            *g_levelsDelayPtr = g_levelsDelayOrig;
        }
        g_levelsDelayPatched = false;
    }
    return true;
}

static void ApplyAllRuntimePatches(bool enable) noexcept {
    ApplyLevelsDelayData(enable);
    for (int i = 0; i < g_immPatchCount; ++i) {
        ApplySingleBytePatch(g_immPatches[i], enable);
    }
}

// ============================================================================
// Hooks
// ============================================================================
struct SyntheticTimerEvent {
    uintptr_t unused = 0;
    uint32_t  type = 0;
};
static_assert(offsetof(SyntheticTimerEvent, type) == 8, "PWEvent type offset");

static int64_t HookDirectLevels(void* work, void* event) {
    if (!g_origDirectLevels) return 0;
    if (!g_enabled.load(std::memory_order_acquire) || g_shuttingDown.load(std::memory_order_acquire) ||
        !work || !event || !g_getEventType || !g_isTimerEvent) {
        return g_origDirectLevels(work, event);
    }

    const uint32_t evType = g_getEventType(event);
    if (g_isTimerEvent(evType) != 0) {
        if (g_observedTimerEventType.load(std::memory_order_relaxed) == 0) {
            g_observedTimerEventType.store(evType, std::memory_order_release);
        }
        if (tl_levelsThrottle.rendering) {
            return g_origDirectLevels(work, event);
        }
        tl_levelsThrottle.rendering = true;
        tl_levelsThrottle.hasFrame = true;
        tl_levelsThrottle.lastFrameMs = GetTickCount64();
        const int64_t r = g_origDirectLevels(work, event);
        tl_levelsThrottle.rendering = false;
        return r;
    }

    const uint32_t changeAtom = (g_getAtomId && g_levelsChangeAtomGlobal) ? g_getAtomId(g_levelsChangeAtomGlobal) : 0u;
    const int64_t res = g_origDirectLevels(work, event);
    if (changeAtom != 0u && evType == changeAtom && !tl_levelsThrottle.rendering) {
        // Direct mode has PWLookupTableFilterHandler* at +0x30, preview checkbox at +0x00, dirty flag at +0x190.
        const auto* wb = static_cast<const uint8_t*>(work);
        void* handler = nullptr;
        int32_t previewOn = 0;
        int32_t dirty = 0;
        std::memcpy(&previewOn, wb + 0x00, sizeof(previewOn));
        std::memcpy(&handler,   wb + 0x30, sizeof(handler));
        std::memcpy(&dirty,     wb + 0x190, sizeof(dirty));
        const uint32_t timerEv = g_observedTimerEventType.load(std::memory_order_acquire);
        if (handler && previewOn != 0 && dirty != 0 && timerEv != 0u) {
            const ULONGLONG now = GetTickCount64();
            if (!tl_levelsThrottle.hasFrame || (now - tl_levelsThrottle.lastFrameMs) >= 16ULL) {
                // Zero out last-input timestamp at +0x20 so (0 + *LevelsDelay) < now is guaranteed
                // even when invoked within the exact same millisecond as the input event.
                int64_t zeroTick = 0;
                std::memcpy(static_cast<uint8_t*>(work) + 0x20, &zeroTick, sizeof(zeroTick));
                SyntheticTimerEvent tick{ 0, timerEv };
                tl_levelsThrottle.rendering = true;
                tl_levelsThrottle.hasFrame = true;
                tl_levelsThrottle.lastFrameMs = now;
                g_origDirectLevels(work, &tick);
                tl_levelsThrottle.rendering = false;
            }
        }
    }
    return res;
}

static int64_t HookAdjLayerDispatcher(void* a, void* b, int32_t c) {
    if (!g_origAdjLayerDisp) return 0;
    struct DepthGuard {
        DepthGuard() noexcept { ++tl_adjLayerModalDepth; }
        ~DepthGuard() noexcept { --tl_adjLayerModalDepth; }
    } guard;
    return g_origAdjLayerDisp(a, b, c);
}

static void HookUdmCanvasDispatch(void* viewShared, void* memberFn, void* duration) {
    if (!g_origUdmCanvasDispatch) return;
    if (tl_adjLayerModalDepth > 0 && g_enabled.load(std::memory_order_acquire) &&
        !g_shuttingDown.load(std::memory_order_acquire) && duration) {
        auto* nsPtr = reinterpret_cast<int64_t*>(static_cast<uint8_t*>(duration) + 8);
        if (*nsPtr == 10000000LL) {
            *nsPtr = 1000000LL;
            g_origUdmCanvasDispatch(viewShared, memberFn, duration);
            *nsPtr = 10000000LL;
            return;
        }
    }
    g_origUdmCanvasDispatch(viewShared, memberFn, duration);
}

static void HookCspCanvasDispatch4(void* viewShared, void* memberFn, void* rect, void* duration) {
    if (!g_origCspCanvasDispatch4) return;
    if (tl_adjLayerModalDepth > 0 && g_enabled.load(std::memory_order_acquire) &&
        !g_shuttingDown.load(std::memory_order_acquire) && duration) {
        auto* nsPtr = reinterpret_cast<int64_t*>(static_cast<uint8_t*>(duration) + 8);
        if (*nsPtr == 10000000LL) {
            *nsPtr = 1000000LL;
            g_origCspCanvasDispatch4(viewShared, memberFn, rect, duration);
            *nsPtr = 10000000LL;
            return;
        }
    }
    g_origCspCanvasDispatch4(viewShared, memberFn, rect, duration);
}

static void HookCspCanvasRequestV4(void* view, void* rect, void* duration, int32_t resetMode) {
    if (!g_origCspCanvasRequestV4) return;
    if (tl_adjLayerModalDepth > 0 && g_enabled.load(std::memory_order_acquire) &&
        !g_shuttingDown.load(std::memory_order_acquire) && duration) {
        auto* nsPtr = reinterpret_cast<int64_t*>(static_cast<uint8_t*>(duration) + 8);
        if (*nsPtr == 10000000LL) {
            alignas(8) uint8_t fastDur[16]{};
            std::memcpy(fastDur, duration, 16);
            int64_t oneMs = 1000000LL;
            std::memcpy(fastDur + 8, &oneMs, 8);
            g_origCspCanvasRequestV4(view, rect, fastDur, resetMode);
            return;
        }
    }
    g_origCspCanvasRequestV4(view, rect, duration, resetMode);
}

static void SaveEnabledToIni(bool enabled) noexcept {
    if (g_iniPath.empty()) return;
    WritePrivateProfileStringW(L"TonalSmooth", L"Enabled", enabled ? L"1" : L"0", g_iniPath.c_str());
}

} // namespace

// ============================================================================
// Pure zero-RVA PE decoder (works identically on UDM 4.0.5 & CSP 5.2.1+)
// ============================================================================
bool ResolveHostTargets(const uint8_t* imgBase, ResolvedTargets& out) noexcept {
    out = {};
    PeImageView pe{};
    if (!pe.Parse(imgBase)) return false;

    const uint8_t* t = pe.text.ptr;
    const size_t tSz = pe.text.sz;

    // 1. Locate DurationSetMs: imul rax, rdx, 1000000; mov [rcx+8], rax; ret
    static constexpr uint8_t kSetMsPat[] = {
        0x48, 0x69, 0xc2, 0x40, 0x42, 0x0f, 0x00, 0x48, 0x89, 0x41, 0x08, 0xc3
    };
    uint32_t rvaDurationSetMs = 0;
    if (const uint8_t* pSet = FindBytes(t, tSz, kSetMsPat, sizeof(kSetMsPat))) {
        if (!FindBytes(pSet + 1, static_cast<size_t>((t + tSz) - (pSet + 1)), kSetMsPat, sizeof(kSetMsPat))) {
            rvaDurationSetMs = pe.RvaOf(pSet);
        }
    }

    // 2. Locate DurationCtorFromMs: lea rax, [rip+...]; mov [rcx], rax; imul rax, rdx, 1000000; mov [rcx+8], rax
    static constexpr uint8_t kImulPat[] = { 0x48, 0x69, 0xc2, 0x40, 0x42, 0x0f, 0x00, 0x48, 0x89, 0x41, 0x08 };
    uint32_t rvaDurationCtorMs = 0;
    for (const uint8_t* cur = t; cur + sizeof(kImulPat) <= t + tSz; ) {
        const uint8_t* hit = FindBytes(cur, static_cast<size_t>((t + tSz) - cur), kImulPat, sizeof(kImulPat));
        if (!hit) break;
        if (hit >= t + 10 && hit[-10] == 0x48 && hit[-9] == 0x8d && hit[-8] == 0x05 &&
            hit[-3] == 0x48 && hit[-2] == 0x89 && hit[-1] == 0x01) {
            const uint8_t* fn = hit - 10;
            // CSP 5.2.1 has optional 4-byte `sub rsp, 0x18` (`48 83 ec 18`) right before `lea rax, [rip+...]`
            if (fn >= t + 4 && fn[-4] == 0x48 && fn[-3] == 0x83 && fn[-2] == 0xec) {
                fn -= 4;
            }
            if (rvaDurationCtorMs == 0) {
                rvaDurationCtorMs = pe.RvaOf(fn);
            } else {
                rvaDurationCtorMs = 0; // ambiguous
                break;
            }
        }
        cur = hit + 1;
    }

    // 3. Direct Levels (色阶修正): unique 200ms skip-timer gate + [rbx+0x190] dirty flag
    static constexpr uint8_t kLevelsGatePat[] = {
        0x48, 0x03, 0x4b, 0x20,             // add rcx, [rbx+0x20]
        0x48, 0x3b, 0xc8,                   // cmp rcx, rax
        0x7d, 0x61,                         // jge +0x61
        0x48, 0x8d, 0x4b, 0x08,             // lea rcx, [rbx+8]
        0xba, 0x40, 0xe2, 0x01, 0x00        // mov edx, 0x1e240
    };
    static constexpr uint8_t kLevelsDirtyPat[] = { 0x83, 0xbb, 0x90, 0x01, 0x00, 0x00, 0x00 };
    static constexpr uint8_t kLevelsPrologue[] = {
        0x48, 0x89, 0x5c, 0x24, 0x18, 0x55, 0x56, 0x57, 0x48, 0x81, 0xec, 0xf0, 0x02, 0x00, 0x00
    };
    for (const uint8_t* cur = t; cur + sizeof(kLevelsGatePat) + 48 <= t + tSz; ) {
        const uint8_t* hit = FindBytes(cur, static_cast<size_t>((t + tSz) - cur), kLevelsGatePat, sizeof(kLevelsGatePat));
        if (!hit) break;
        if (FindBytes(hit, 48, kLevelsDirtyPat, sizeof(kLevelsDirtyPat)) &&
            hit >= t + 0x20 && hit[-6] == 0x8bu && hit[-5] == 0x0du) {
            const uint32_t delayRva = DecodeRel32Target(pe, hit - 4, 4);
            uint32_t delayVal = 0;
            if (pe.InData(delayRva, 4) && ReadU32FromPe(pe, delayRva, delayVal) &&
                (delayVal == 200u || delayVal == 0u)) {
                out.rvaDirectLevelsDelayData = delayRva;
                const size_t backWin = (static_cast<size_t>(hit - t) > 0x400u) ? 0x400u : static_cast<size_t>(hit - t);
                if (const uint8_t* fn = RFindBytes(hit - backWin, backWin, kLevelsPrologue, sizeof(kLevelsPrologue))) {
                    // Decode GetEventType (+0x27: 48 8b ca e8 rel32), changeAtomGlobal + GetAtomId (+0x33: 48 8d 0d disp32 e8 rel32),
                    // and IsTimerEvent (hit - 0x19: 8b cd e8 rel32)
                    if (fn + 0x48 < hit &&
                        fn[0x27] == 0x48 && fn[0x28] == 0x8b && fn[0x29] == 0xca && fn[0x2a] == 0xe8 &&
                        fn[0x33] == 0x48 && fn[0x34] == 0x8d && fn[0x35] == 0x0d && fn[0x3a] == 0xe8 &&
                        hit[-0x19] == 0x8b && hit[-0x18] == 0xcd && hit[-0x17] == 0xe8) {
                        out.rvaDirectLevelsCallback   = pe.RvaOf(fn);
                        out.rvaGetEventType           = DecodeRel32Target(pe, fn + 0x2b, 4);
                        out.rvaLevelsChangeAtomGlobal = DecodeRel32Target(pe, fn + 0x36, 4);
                        out.rvaGetAtomId              = DecodeRel32Target(pe, fn + 0x3b, 4);
                        out.rvaIsTimerEvent           = DecodeRel32Target(pe, hit - 0x16, 4);
                    }
                }
                break;
            }
        }
        cur = hit + 1;
    }

    // 4. Direct Gradient Map (渐变映射): 50ms param delay + 50ms progressive continuation delay
    if (rvaDurationSetMs != 0) {
        static constexpr uint8_t kMovEdx50[]    = { 0xba, 0x32, 0x00, 0x00, 0x00 };
        static constexpr uint8_t kLeaEdxRbx50[] = { 0x8d, 0x53, 0x32 };
        static constexpr uint8_t kGradDirty[]   = { 0xc7, 0x43, 0x50, 0x01, 0x00, 0x00, 0x00 };
        static constexpr uint8_t kCmpRax50Jg[]  = { 0x48, 0x83, 0xf8, 0x32, 0x7f };
        int gpMatches = 0;
        for (size_t i = 16; i + 0x90 < tSz; ++i) {
            if (t[i] != 0xe8) continue;
            if (DecodeRel32Target(pe, t + i + 1, 4) != rvaDurationSetMs) continue;
            const uint8_t* pre = t + i - 12;
            const uint8_t* m50 = RFindBytes(pre, 12, kMovEdx50, sizeof(kMovEdx50));
            if (!m50) continue;
            if (!FindBytes(t + i, 0x90, kGradDirty, sizeof(kGradDirty))) continue;
            ++gpMatches;
            if (gpMatches > 1) {
                out.rvaGradientParamImm50 = 0;
                out.rvaGradientFrameImm50 = 0;
                break;
            }
            out.rvaGradientParamImm50 = pe.RvaOf(m50 + 1);
            const size_t fwdMax = (tSz - i > 0x600u) ? 0x600u : (tSz - i);
            if (const uint8_t* c50 = FindBytes(t + i, fwdMax, kCmpRax50Jg, sizeof(kCmpRax50Jg))) {
                const size_t subMax = (static_cast<size_t>((t + tSz) - c50) > 0x40u) ? 0x40u : static_cast<size_t>((t + tSz) - c50);
                if (const uint8_t* f1 = FindBytes(c50, subMax, kMovEdx50, sizeof(kMovEdx50))) {
                    out.rvaGradientFrameImm50 = pe.RvaOf(f1 + 1);
                } else if (const uint8_t* f2 = FindBytes(c50, subMax, kLeaEdxRbx50, sizeof(kLeaEdxRbx50))) {
                    out.rvaGradientFrameImm50 = pe.RvaOf(f2 + 2);
                }
            }
        }
    }

    // 5. Direct Color Transfer (颜色参考 / 色彩参考): RTTI URColorTransferSettingsView + 2x 50ms timers
    if (rvaDurationCtorMs != 0) {
        void** ctVt = FindVtableByRtti(pe, ".?AVURColorTransferSettingsView@Urza@Planeswalker@@");
        if (ctVt && pe.InCode(static_cast<const uint8_t*>(ctVt[1]))) {
            const uint32_t anchor = pe.RvaOf(static_cast<const uint8_t*>(ctVt[1]));
            const size_t lo = (anchor > pe.text.va + 0x8000u) ? (anchor - 0x8000u - pe.text.va) : 16u;
            const size_t hi = ((anchor + 0x8000u) < (pe.text.va + tSz - 16u)) ? (anchor + 0x8000u - pe.text.va) : (tSz - 16u);
            static constexpr uint8_t kMovEdx50[]    = { 0xba, 0x32, 0x00, 0x00, 0x00 };
            static constexpr uint8_t kLeaEdxRbx50[] = { 0x8d, 0x53, 0x32 };
            uint32_t found[3]{};
            int count = 0;
            for (size_t i = lo; i < hi; ++i) {
                if (t[i] != 0xe8) continue;
                if (DecodeRel32Target(pe, t + i + 1, 4) != rvaDurationCtorMs) continue;
                const uint8_t* pre = t + i - 12;
                uint32_t immRva = 0;
                if (const uint8_t* k1 = RFindBytes(pre, 12, kMovEdx50, sizeof(kMovEdx50))) {
                    immRva = pe.RvaOf(k1 + 1);
                } else if (const uint8_t* k2 = RFindBytes(pre, 12, kLeaEdxRbx50, sizeof(kLeaEdxRbx50))) {
                    immRva = pe.RvaOf(k2 + 2);
                }
                if (immRva != 0 && count < 3) {
                    found[count++] = immRva;
                }
            }
            if (count == 2) {
                out.rvaColorTransferFrameImm50 = found[0];
                out.rvaColorTransferParamImm50 = found[1];
            }
        }
    }

    // 6. Unified Adjustment Layer Modal Dispatcher (handles New + Edit for ALL 8 adjustment layer types)
    {
        static constexpr uint8_t kAdjPart1[] = {
            0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57, 0x48, 0x83, 0xec
        };
        static constexpr uint8_t kAdjPart2[] = {
            0x41, 0x8b, 0xf0, 0x48, 0x8b, 0xfa, 0x48, 0x8b, 0xd9, 0x48, 0x8b, 0x01, 0xff, 0x90
        };
        int adjHits = 0;
        for (const uint8_t* cur = t; cur + 32 <= t + tSz; ) {
            const uint8_t* hit = FindBytes(cur, static_cast<size_t>((t + tSz) - cur), kAdjPart1, sizeof(kAdjPart1));
            if (!hit || hit + 29 > t + tSz) break;
            if (std::memcmp(hit + 15, kAdjPart2, sizeof(kAdjPart2)) == 0) {
                ++adjHits;
                out.rvaAdjLayerDispatcher = (adjHits == 1) ? pe.RvaOf(hit) : 0u;
            }
            cur = hit + 1;
        }
    }

    // 7. CanvasView 10ms -> 1ms progressive refresh path during Adjustment Layer modals
    if (rvaDurationCtorMs != 0 && out.rvaAdjLayerDispatcher != 0) {
        static constexpr uint8_t kMovEdx10LeaRsp40[] = {
            0xba, 0x0a, 0x00, 0x00, 0x00, 0x48, 0x8d, 0x4c, 0x24, 0x40
        };
        static constexpr uint8_t kUdmDispatchCall[] = {
            0x4c, 0x8d, 0x44, 0x24, 0x40, 0x48, 0x8d, 0x54, 0x24, 0x30, 0x48, 0x8d, 0x4c, 0x24, 0x20, 0xe8
        };
        static constexpr uint8_t kCspDispatch4Call[] = {
            0x4c, 0x8d, 0x4c, 0x24, 0x40, 0x4c, 0x8b, 0xc7, 0x48, 0x8d, 0x54, 0x24, 0x30, 0x48, 0x8d, 0x4c, 0x24, 0x20, 0xe8
        };
        static constexpr uint8_t kCspV4ThunkCall[] = {
            0x45, 0x33, 0xc9, 0x4c, 0x8d, 0x44, 0x24, 0x40, 0x48, 0x8b, 0xd3, 0x48, 0x8b, 0xc8, 0xe8
        };
        uint32_t udmDisp = 0;
        uint32_t cspDisp4 = 0;
        uint32_t cspSlotOff = 0;
        for (size_t i = 16; i + 0x80 < tSz; ++i) {
            if (t[i] != 0xe8) continue;
            if (DecodeRel32Target(pe, t + i + 1, 4) != rvaDurationCtorMs) continue;
            if (std::memcmp(t + i - 10, kMovEdx10LeaRsp40, sizeof(kMovEdx10LeaRsp40)) != 0) continue;
            const uint8_t* post = t + i + 5;
            if (const uint8_t* ku = FindBytes(post, 0x70, kUdmDispatchCall, sizeof(kUdmDispatchCall))) {
                const uint32_t target = DecodeRel32Target(pe, ku + sizeof(kUdmDispatchCall), 4);
                if (target != 0 && (udmDisp == 0 || udmDisp == target)) udmDisp = target;
            }
            if (const uint8_t* k4 = FindBytes(post, 0x70, kCspDispatch4Call, sizeof(kCspDispatch4Call))) {
                const uint32_t target = DecodeRel32Target(pe, k4 + sizeof(kCspDispatch4Call), 4);
                if (target != 0 && (cspDisp4 == 0 || cspDisp4 == target)) cspDisp4 = target;
            }
            if (const uint8_t* kc = FindBytes(post, 0x70, kCspV4ThunkCall, sizeof(kCspV4ThunkCall))) {
                const uint32_t thunk = DecodeRel32Target(pe, kc + sizeof(kCspV4ThunkCall), 4);
                if (thunk != 0 && thunk + 9 <= pe.imageSize) {
                    const uint8_t* tb = pe.base + thunk;
                    if (tb[0] == 0x48 && tb[1] == 0x8b && tb[2] == 0x01 && tb[3] == 0xff && tb[4] == 0xa0) {
                        uint32_t so = 0;
                        std::memcpy(&so, tb + 5, 4);
                        if (so >= 0x100u && so <= 0x800u && (so % 8u) == 0u) {
                            if (cspSlotOff == 0 || cspSlotOff == so) cspSlotOff = so;
                        }
                    }
                }
            }
        }
        if (udmDisp != 0) {
            out.rvaUdmCanvasDispatch = udmDisp;
        } else if (cspDisp4 != 0) {
            out.rvaCspCanvasDispatch4 = cspDisp4;
        } else if (cspSlotOff != 0) {
            if (void** cvVt = FindVtableByRtti(pe, ".?AVPWCanvasView@Planeswalker@@")) {
                out.rvaCanvasViewVtable = pe.RvaOf(reinterpret_cast<const uint8_t*>(cvVt));
                out.canvasRequestSlotOffset = cspSlotOff;
            }
        }
    }

    return out.HasAnyTarget();
}

// ============================================================================
// Lifecycle & Live Control
// ============================================================================
bool Initialize(unsigned char* hostBase, const wchar_t* iniPath) noexcept {
    if (!hostBase) return false;
    g_shuttingDown.store(false, std::memory_order_release);
    g_hostBase = hostBase;
    g_iniPath = iniPath ? iniPath : L"";
    ReloadFromIni();

    ResolvedTargets targets{};
    if (!ResolveHostTargets(hostBase, targets)) {
        CspIdleLog("TonalSmoothModule: no compatible targets resolved on this host.");
        g_available.store(false, std::memory_order_release);
        return false;
    }
    g_targets = targets;

    int activeItems = 0;

    // 1. Direct Levels: writable .data delay global + 16ms frame-paced hook
    if (targets.rvaDirectLevelsDelayData != 0) {
        auto* ptr = reinterpret_cast<uint32_t*>(hostBase + targets.rvaDirectLevelsDelayData);
        if (*ptr == 200u || *ptr == 0u) {
            g_levelsDelayPtr = ptr;
            g_levelsDelayOrig = (*ptr == 0u) ? 200u : *ptr;
            ++activeItems;
        }
    }
    bool levelsHookOk = false;
    if (targets.rvaDirectLevelsCallback != 0 && targets.rvaGetEventType != 0 &&
        targets.rvaIsTimerEvent != 0 && targets.rvaGetAtomId != 0 && targets.rvaLevelsChangeAtomGlobal != 0) {
        uint8_t* fn = hostBase + targets.rvaDirectLevelsCallback;
        uint8_t orig[15]{};
        std::memcpy(orig, fn, sizeof(orig));
        g_getEventType = reinterpret_cast<GetEventTypeFn>(hostBase + targets.rvaGetEventType);
        g_getAtomId    = reinterpret_cast<GetAtomIdFn>(hostBase + targets.rvaGetAtomId);
        g_isTimerEvent = reinterpret_cast<IsTimerEventFn>(hostBase + targets.rvaIsTimerEvent);
        g_levelsChangeAtomGlobal = hostBase + targets.rvaLevelsChangeAtomGlobal;
        levelsHookOk = InstallNativeHook(fn, reinterpret_cast<void*>(HookDirectLevels), orig, sizeof(orig), &g_origDirectLevels);
        if (levelsHookOk) ++activeItems;
    }

    // 2. Direct GradientMap (2x 50ms) + Direct ColorTransfer (2x 50ms)
    g_immPatchCount = 0;
    auto registerImm50 = [&](uint32_t rva) {
        if (rva == 0 || g_immPatchCount >= 4) return;
        uint8_t* p = hostBase + rva;
        if (*p == 0x32u) {
            g_immPatches[g_immPatchCount++] = { p, 0x32u, 0x01u, false };
            ++activeItems;
        }
    };
    registerImm50(targets.rvaGradientParamImm50);
    registerImm50(targets.rvaGradientFrameImm50);
    registerImm50(targets.rvaColorTransferParamImm50);
    registerImm50(targets.rvaColorTransferFrameImm50);

    // 3. Adjustment Layer Modal Dispatcher + CanvasView 10ms -> 1ms speedup
    bool adjCanvasOk = false;
    if (targets.rvaAdjLayerDispatcher != 0 &&
        (targets.rvaUdmCanvasDispatch != 0 || targets.rvaCspCanvasDispatch4 != 0 ||
         (targets.rvaCanvasViewVtable != 0 && targets.canvasRequestSlotOffset != 0))) {
        uint8_t* dispFn = hostBase + targets.rvaAdjLayerDispatcher;
        uint8_t dispOrig[15]{};
        std::memcpy(dispOrig, dispFn, sizeof(dispOrig));
        if (InstallNativeHook(dispFn, reinterpret_cast<void*>(HookAdjLayerDispatcher), dispOrig, sizeof(dispOrig), &g_origAdjLayerDisp)) {
            if (targets.rvaUdmCanvasDispatch != 0) {
                uint8_t* cvFn = hostBase + targets.rvaUdmCanvasDispatch;
                uint8_t cvOrig[15]{};
                std::memcpy(cvOrig, cvFn, sizeof(cvOrig));
                adjCanvasOk = InstallNativeHook(cvFn, reinterpret_cast<void*>(HookUdmCanvasDispatch), cvOrig, sizeof(cvOrig), &g_origUdmCanvasDispatch);
            } else if (targets.rvaCspCanvasDispatch4 != 0) {
                uint8_t* cvFn = hostBase + targets.rvaCspCanvasDispatch4;
                uint8_t cvOrig[15]{};
                std::memcpy(cvOrig, cvFn, sizeof(cvOrig));
                adjCanvasOk = InstallNativeHook(cvFn, reinterpret_cast<void*>(HookCspCanvasDispatch4), cvOrig, sizeof(cvOrig), &g_origCspCanvasDispatch4);
            } else {
                auto** slot = reinterpret_cast<void**>(hostBase + targets.rvaCanvasViewVtable + targets.canvasRequestSlotOffset);
                DWORD oldProt = 0;
                if (CspVirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &oldProt)) {
                    g_origCspCanvasRequestV4 = reinterpret_cast<CspCanvasRequestV4Fn>(*slot);
                    *slot = reinterpret_cast<void*>(HookCspCanvasRequestV4);
                    DWORD ignored = 0;
                    CspVirtualProtect(slot, sizeof(void*), oldProt, &ignored);
                    g_cspCanvasVtableSlot = slot;
                    adjCanvasOk = true;
                }
            }
            if (adjCanvasOk) ++activeItems;
        }
    }

    const bool ready = activeItems > 0;
    g_available.store(ready, std::memory_order_release);
    if (ready && g_enabled.load(std::memory_order_acquire)) {
        ApplyAllRuntimePatches(true);
    }

    char line[320];
    std::snprintf(line, sizeof(line),
        "TonalSmoothModule: ready=%d enabled=%d (directLevelsData=%d hook=%d, gradImm50=%d/%d, colorTransferImm50=%d/%d, adjLayerCanvas1ms=%d).",
        ready ? 1 : 0,
        g_enabled.load(std::memory_order_acquire) ? 1 : 0,
        g_levelsDelayPtr ? 1 : 0,
        levelsHookOk ? 1 : 0,
        targets.rvaGradientParamImm50 ? 1 : 0,
        targets.rvaGradientFrameImm50 ? 1 : 0,
        targets.rvaColorTransferParamImm50 ? 1 : 0,
        targets.rvaColorTransferFrameImm50 ? 1 : 0,
        adjCanvasOk ? 1 : 0);
    CspIdleLog(line);
    return ready;
}

void Shutdown() noexcept {
    g_shuttingDown.store(true, std::memory_order_release);
    ApplyAllRuntimePatches(false);
    if (g_cspCanvasVtableSlot && g_origCspCanvasRequestV4) {
        DWORD oldProt = 0;
        if (CspVirtualProtect(g_cspCanvasVtableSlot, sizeof(void*), PAGE_READWRITE, &oldProt)) {
            *g_cspCanvasVtableSlot = reinterpret_cast<void*>(g_origCspCanvasRequestV4);
            DWORD ignored = 0;
            CspVirtualProtect(g_cspCanvasVtableSlot, sizeof(void*), oldProt, &ignored);
        }
        g_cspCanvasVtableSlot = nullptr;
    }
    g_available.store(false, std::memory_order_release);
}

bool Available() noexcept {
    return g_available.load(std::memory_order_acquire);
}

bool Requested() noexcept {
    return g_requested.load(std::memory_order_acquire);
}

bool Active() noexcept {
    return g_available.load(std::memory_order_acquire) && g_enabled.load(std::memory_order_acquire);
}

bool Enabled() noexcept {
    return g_enabled.load(std::memory_order_acquire);
}

bool SetEnabled(bool enabled) noexcept {
    g_enabled.store(enabled, std::memory_order_release);
    if (g_available.load(std::memory_order_acquire) && !g_shuttingDown.load(std::memory_order_acquire)) {
        ApplyAllRuntimePatches(enabled);
    }
    return true;
}

void CommitPreference(bool enabled) noexcept {
    g_requested.store(enabled, std::memory_order_release);
    SaveEnabledToIni(enabled);
}

void ReloadFromIni() noexcept {
    if (g_iniPath.empty()) {
        g_requested.store(true, std::memory_order_release);
        g_enabled.store(true, std::memory_order_release);
        return;
    }
    const UINT v = GetPrivateProfileIntW(L"TonalSmooth", L"Enabled", 1, g_iniPath.c_str());
    const bool on = (v != 0);
    g_requested.store(on, std::memory_order_release);
    g_enabled.store(on, std::memory_order_release);
}

} // namespace TonalSmoothModule
