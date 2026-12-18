#include "NativeFilterPassModule.h"
#include "CspPlus.h"
#include "NativeBridge.h"
#include "NativeFilterPassApi.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>

extern "C" BOOL WINAPI CspVirtualProtect(LPVOID, SIZE_T, DWORD, PDWORD);

namespace NativeFilterPassModule {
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

    bool Parse(const uint8_t* imgBase) {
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

    bool InCode(const uint8_t* p) const {
        if (!p || !text.ptr) return false;
        const uintptr_t a = reinterpret_cast<uintptr_t>(p);
        const uintptr_t b = reinterpret_cast<uintptr_t>(text.ptr);
        return a >= b && a < b + text.sz;
    }

    bool InRdata(const uint8_t* p) const {
        if (!p || !rdata.ptr) return false;
        const uintptr_t a = reinterpret_cast<uintptr_t>(p);
        const uintptr_t b = reinterpret_cast<uintptr_t>(rdata.ptr);
        return a >= b && a < b + rdata.sz;
    }
};

static const uint8_t* FindBytes(const uint8_t* hay, size_t hayLen, const uint8_t* pat, size_t patLen) {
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

static void** FindVtableByRtti(const PeImageView& pe, const char* rttiName) {
    if (!rttiName || !pe.data.ptr || !pe.rdata.ptr) return nullptr;
    const size_t nameLen = std::strlen(rttiName) + 1; // include NUL
    const uint8_t* nameHit = FindBytes(pe.data.ptr, pe.data.sz, reinterpret_cast<const uint8_t*>(rttiName), nameLen);
    if (!nameHit) return nullptr;
    const uint32_t nameRva = static_cast<uint32_t>(nameHit - pe.base);
    if (nameRva < 0x10u) return nullptr;
    const uint32_t tdRva = nameRva - 0x10u;

    // Scan .rdata for CompleteObjectLocator (sig=1, offset=0, cdOffset=0, pTypeDescriptor=tdRva)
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
        // Validate slot 0 points inside .text (some interfaces like PWVOffscreenAccessor store non-code metadata at slot 1)
        if (pe.InCode(static_cast<const uint8_t*>(vt[0]))) return vt;
    }
    return nullptr;
}

static bool FunctionReferencesTarget(const PeImageView& pe, const uint8_t* fn, const uint8_t* target, size_t scanLen) {
    if (!pe.InCode(fn)) return false;
    const size_t maxLen = static_cast<size_t>((pe.text.ptr + pe.text.sz) - fn);
    const size_t n = (scanLen < maxLen) ? scanLen : maxLen;
    for (size_t i = 0; i + 6 <= n; ++i) {
        if (fn[i] == 0x8du && (fn[i + 1] & 0xc7u) == 0x05u) {
            int32_t disp = 0;
            std::memcpy(&disp, fn + i + 2, 4);
            const uint8_t* ripTarget = fn + i + 6 + disp;
            if (ripTarget == target) return true;
        }
    }
    return false;
}

static bool ResolveHostOffscreenApi(
    const PeImageView& pe,
    void** cfPassVt,
    void** lutCfVt,
    NativeOffscreenHostApi& outApi)
{
    std::memset(&outApi, 0, sizeof(outApi));
    outApi.structSize = sizeof(outApi);
    if (!cfPassVt || !lutCfVt) return false;

    void** accVt = FindVtableByRtti(pe, ".?AVPWVOffscreenAccessor@Planeswalker@@");
    if (!accVt) return false;
    const uint8_t* accVtBytes = reinterpret_cast<const uint8_t*>(accVt);

    // 1. Scan PWColorFilterPass::ExecuteStep (slot 3) for Accessor_Ctor, Accessor_Lock, Accessor_Dtor, and worker thunk.
    const uint8_t* execFn = static_cast<const uint8_t*>(cfPassVt[3]);
    if (!pe.InCode(execFn)) return false;
    constexpr size_t kExecScan = 0x340;
    const size_t execMax = static_cast<size_t>((pe.text.ptr + pe.text.sz) - execFn);
    const size_t execLen = (kExecScan < execMax) ? kExecScan : execMax;

    const uint8_t* ctorFn = nullptr;
    const uint8_t* lockFn = nullptr;
    const uint8_t* dtorFn = nullptr;
    const uint8_t* prevTarget = nullptr;
    bool expectLockNext = false;

    for (size_t i = 0; i + 5 <= execLen; ++i) {
        if (execFn[i] != 0xe8u) continue;
        int32_t disp = 0;
        std::memcpy(&disp, execFn + i + 1, 4);
        const uint8_t* tgt = execFn + i + 5 + disp;
        if (!pe.InCode(tgt)) continue;
        if (expectLockNext) {
            lockFn = tgt;
            expectLockNext = false;
            i += 4;
            continue;
        }
        if (!ctorFn && FunctionReferencesTarget(pe, tgt, accVtBytes, 0x20)) {
            ctorFn = tgt;
            expectLockNext = true;
            i += 4;
            continue;
        } else if (ctorFn && tgt != ctorFn && FunctionReferencesTarget(pe, tgt, accVtBytes, 0x20)) {
            dtorFn = tgt;
            i += 4;
            continue;
        }
        prevTarget = tgt;
        (void)prevTarget;
    }

    // 2. Locate PWColorFilterPass worker body via std::function vtable (`lea rax, [rip+disp]` into .rdata, slot1 = `48 8b 09 e9 rel32`)
    const uint8_t* workerFn = nullptr;
    for (size_t i = 0; i + 7 <= execLen; ++i) {
        if (execFn[i] == 0x48u && execFn[i + 1] == 0x8du && execFn[i + 2] == 0x05u) {
            int32_t disp = 0;
            std::memcpy(&disp, execFn + i + 3, 4);
            const uint8_t* tbl = execFn + i + 7 + disp;
            if (!pe.InRdata(tbl) || !pe.InRdata(tbl + 15)) continue;
            const uint8_t* s1 = nullptr;
            std::memcpy(&s1, tbl + 8, 8);
            if (!pe.InCode(s1)) continue;
            if (s1[0] == 0x48u && s1[1] == 0x8bu && s1[2] == 0x09u && s1[3] == 0xe9u) {
                int32_t wdisp = 0;
                std::memcpy(&wdisp, s1 + 4, 4);
                const uint8_t* wb = s1 + 8 + wdisp;
                if (pe.InCode(wb)) {
                    workerFn = wb;
                    break;
                }
            }
        }
    }

    // 3. Scan worker body for Accessor_LockRect (call immediately after 1st ctor call) and Accessor_MoveTo (`48 8d 41 28` + `48 83 c1 38`)
    const uint8_t* lockRectFn = nullptr;
    const uint8_t* moveToFn   = nullptr;
    if (workerFn && ctorFn) {
        constexpr size_t kWorkerScan = 0x2a0;
        const size_t wMax = static_cast<size_t>((pe.text.ptr + pe.text.sz) - workerFn);
        const size_t wLen = (kWorkerScan < wMax) ? kWorkerScan : wMax;
        bool expectLockRectNext = false;
        static constexpr uint8_t kPatLea28[4] = { 0x48, 0x8d, 0x41, 0x28 };
        static constexpr uint8_t kPatAdd38[4] = { 0x48, 0x83, 0xc1, 0x38 };
        for (size_t i = 0; i + 5 <= wLen; ++i) {
            if (workerFn[i] != 0xe8u) continue;
            int32_t disp = 0;
            std::memcpy(&disp, workerFn + i + 1, 4);
            const uint8_t* tgt = workerFn + i + 5 + disp;
            if (!pe.InCode(tgt)) continue;
            if (expectLockRectNext && !lockRectFn) {
                lockRectFn = tgt;
                expectLockRectNext = false;
                i += 4;
                continue;
            }
            if (tgt == ctorFn && !lockRectFn) {
                expectLockRectNext = true;
                i += 4;
                continue;
            }
            if (!moveToFn) {
                const size_t tMax = static_cast<size_t>((pe.text.ptr + pe.text.sz) - tgt);
                const size_t tLen = (tMax < 0x28) ? tMax : 0x28;
                if (FindBytes(tgt, tLen, kPatLea28, 4) && FindBytes(tgt, tLen, kPatAdd38, 4)) {
                    moveToFn = tgt;
                }
            }
        }
    }

    // 4. Scan PWLookupTableColorFilter::Apply (slot 1) for Lut_GetTable (`add rax, 0x20000` -> `48 05 00 00 02 00`)
    const uint8_t* lutGetFn = nullptr;
    const uint8_t* lutApplyFn = static_cast<const uint8_t*>(lutCfVt[1]);
    if (pe.InCode(lutApplyFn)) {
        constexpr size_t kLutScan = 0x260;
        const size_t lMax = static_cast<size_t>((pe.text.ptr + pe.text.sz) - lutApplyFn);
        const size_t lLen = (kLutScan < lMax) ? kLutScan : lMax;
        static constexpr uint8_t kPatAdd20000[6] = { 0x48, 0x05, 0x00, 0x00, 0x02, 0x00 };
        for (size_t i = 0; i + 5 <= lLen; ++i) {
            if (lutApplyFn[i] != 0xe8u) continue;
            int32_t disp = 0;
            std::memcpy(&disp, lutApplyFn + i + 1, 4);
            const uint8_t* tgt = lutApplyFn + i + 5 + disp;
            if (!pe.InCode(tgt)) continue;
            const size_t tMax = static_cast<size_t>((pe.text.ptr + pe.text.sz) - tgt);
            const size_t tLen = (tMax < 0x28) ? tMax : 0x28;
            if (FindBytes(tgt, tLen, kPatAdd20000, 6)) {
                lutGetFn = tgt;
                break;
            }
        }
    }

    if (!ctorFn || !dtorFn || !lockFn || !lockRectFn || !moveToFn || !lutGetFn) {
        return false;
    }

    outApi.accessorCtor     = reinterpret_cast<void*(*)(void*, void*)>(const_cast<uint8_t*>(ctorFn));
    outApi.accessorDtor     = reinterpret_cast<void(*)(void*)>(const_cast<uint8_t*>(dtorFn));
    outApi.accessorLock     = reinterpret_cast<int(*)(void*, int)>(const_cast<uint8_t*>(lockFn));
    outApi.accessorLockRect = reinterpret_cast<int(*)(void*, int, const NativeRect*)>(const_cast<uint8_t*>(lockRectFn));
    outApi.accessorMoveTo   = reinterpret_cast<int(*)(void*, int, int)>(const_cast<uint8_t*>(moveToFn));
    outApi.lutGetTable      = reinterpret_cast<const uint8_t*(*)(void*)>(const_cast<uint8_t*>(lutGetFn));
    return true;
}

// ----------------------------------------------------------------------------
// Per-class vtable hook slots & deferred-prepare state
// ----------------------------------------------------------------------------
using PFN_Dtor        = void* (*)(void*, unsigned int);
using PFN_Prepare     = void  (*)(void*, void*);
using PFN_Reset       = void  (*)(void*);
using PFN_ExecuteStep = int   (*)(void*, void*, void*);

struct HookedPassSlot {
    NativePassKind  kind     = NATIVE_PASS_UNKNOWN;
    const char*     rttiName = nullptr;
    const char*     shortName = nullptr;
    bool            gpuImplemented = false;
    void**          vtable   = nullptr;
    PFN_Dtor        origDtor = nullptr;
    PFN_Prepare     origPrepare = nullptr;
    PFN_Reset       origReset = nullptr;
    PFN_ExecuteStep origExecute = nullptr;
    bool            installed = false;
};

static constexpr size_t kSlotCount = 15;
static HookedPassSlot g_slots[kSlotCount] = {
    { NATIVE_PASS_COLOR_FILTER,           ".?AVPWColorFilterPass@Planeswalker@@",                "ColorFilter",      true  },
    { NATIVE_PASS_GAUSSIAN_BLUR,          ".?AVPWGaussianBlurFilterPass@Planeswalker@@",         "GaussianBlur",     true  },
    { NATIVE_PASS_LATERAL_BLUR,           ".?AVPWLateralBlurFilterPass@Planeswalker@@",          "LateralBlur",      true  },
    { NATIVE_PASS_RADIAL_BLUR,            ".?AVPWRadialBlurFilterPass@Planeswalker@@",           "RadialBlur",       true  },
    { NATIVE_PASS_LENS_BLUR,              ".?AVPWLensBlurFilterPass@Planeswalker@@",             "LensBlur",         true  },
    { NATIVE_PASS_UNSHARP_MASK,           ".?AVPWUnsharpMaskFilterPass@Planeswalker@@",          "UnsharpMask",      true  },
    { NATIVE_PASS_CHROMATIC_ABERRATION,   ".?AVPWChromaticAberrationFilterPass@Planeswalker@@",  "ChromAb",          true  },
    { NATIVE_PASS_FILM_CAMERA_STYLE,      ".?AVPWFilmCameraStyleFilterPass@Planeswalker@@",      "FilmCamera",       true  },
    { NATIVE_PASS_NOISE,                  ".?AVPWNoiseFilterPass@Planeswalker@@",                "Noise",            true  },
    { NATIVE_PASS_FLOW_BASED_ABSTRACTION, ".?AVPWFlowBasedAbstractionFilterPass@Planeswalker@@", "Artistic",         true  },
    // Phase 2 hooks (all 5 remaining built-in PWRasterFilterPass GPU shaders active!)
    { NATIVE_PASS_DRAWING_EXTRACTION,     ".?AVPWDrawingExtractionFilterPass@Planeswalker@@",    "DrawingExtract",   true  },
    { NATIVE_PASS_CRYSTALIZE,             ".?AVPWCrystalizeFilterPass@Planeswalker@@",           "Crystalize",       true  },
    { NATIVE_PASS_DROP_SHADOW,            ".?AVPWDropShadowFilterPass@Planeswalker@@",           "DropShadow",       true  },
    { NATIVE_PASS_GLOW_EFFECT,            ".?AVPWGlowEffectFilterPass@Planeswalker@@",           "GlowEffect",       true  },
    { NATIVE_PASS_INFLATE,                ".?AVPWInflateFilterPass@Planeswalker@@",              "Inflate",          true  },
};

struct PassInstanceState {
    bool deferredPrepare = false;
    bool gpuDone = false;
};

static SRWLOCK                                      g_stateLock = SRWLOCK_INIT;
static std::unordered_map<void*, PassInstanceState> g_instanceStates;

static SRWLOCK                      g_dllLock = SRWLOCK_INIT;
static std::wstring                 g_gpuDllPath;
static HMODULE                      g_gpuDll = nullptr;
static PFN_NativePasses_Execute     g_pfnExecute = nullptr;
static PFN_NativePasses_Shutdown    g_pfnShutdown = nullptr;
static bool                         g_dllLoadAttempted = false;

static NativeOffscreenHostApi       g_hostApi{};
static NativeColorFilterVtables     g_colorFilterVts{};
static std::atomic<bool>            g_active{ false };
static std::atomic<bool>            g_enabled{ true };
static int                          g_installedCount = 0;

static bool EnsureGpuDllLoaded() {
    if (g_pfnExecute) return true;
    AcquireSRWLockExclusive(&g_dllLock);
    if (!g_pfnExecute && !g_dllLoadAttempted) {
        g_dllLoadAttempted = true;
        if (!g_gpuDllPath.empty()) {
            HMODULE mod = LoadLibraryW(g_gpuDllPath.c_str());
            if (mod) {
                auto fnExec = reinterpret_cast<PFN_NativePasses_Execute>(GetProcAddress(mod, "NativePasses_Execute"));
                auto fnShut = reinterpret_cast<PFN_NativePasses_Shutdown>(GetProcAddress(mod, "NativePasses_Shutdown"));
                if (fnExec) {
                    g_gpuDll = mod;
                    g_pfnExecute = fnExec;
                    g_pfnShutdown = fnShut;
                    CspIdleLog("NativeFilterPassModule: loaded SmoothFilter_NativePasses.dll on demand.");
                } else {
                    FreeLibrary(mod);
                    CspIdleLog("NativeFilterPassModule: SmoothFilter_NativePasses.dll missing NativePasses_Execute export.");
                }
            } else {
                CspIdleLog("NativeFilterPassModule: SmoothFilter_NativePasses.dll not found; falling back to native CPU.");
            }
        }
    }
    const bool ok = (g_pfnExecute != nullptr);
    ReleaseSRWLockExclusive(&g_dllLock);
    return ok;
}

static bool ShouldUseGpuForSlot(size_t idx) {
    if (!g_active.load(std::memory_order_acquire) || !g_enabled.load(std::memory_order_acquire)) return false;
    if (!nativeCallbacksActive.load(std::memory_order_acquire)) return false;
    if (!g_slots[idx].gpuImplemented) return false;
    return !g_gpuDllPath.empty();
}

template <size_t Idx>
static void* HookDtor(void* self, unsigned int flags) {
    {
        AcquireSRWLockExclusive(&g_stateLock);
        g_instanceStates.erase(self);
        ReleaseSRWLockExclusive(&g_stateLock);
    }
    return g_slots[Idx].origDtor(self, flags);
}

template <size_t Idx>
static void HookPrepare(void* self, void* ctx) {
    if (ShouldUseGpuForSlot(Idx)) {
        AcquireSRWLockExclusive(&g_stateLock);
        g_instanceStates[self] = PassInstanceState{ true, false };
        ReleaseSRWLockExclusive(&g_stateLock);
        return;
    }
    {
        AcquireSRWLockExclusive(&g_stateLock);
        g_instanceStates.erase(self);
        ReleaseSRWLockExclusive(&g_stateLock);
    }
    g_slots[Idx].origPrepare(self, ctx);
}

template <size_t Idx>
static void HookReset(void* self) {
    {
        AcquireSRWLockExclusive(&g_stateLock);
        g_instanceStates.erase(self);
        ReleaseSRWLockExclusive(&g_stateLock);
    }
    g_slots[Idx].origReset(self);
}

template <size_t Idx>
static int HookExecuteStep(void* self, void* prog, void* ctx) {
    PassInstanceState st{};
    {
        AcquireSRWLockShared(&g_stateLock);
        auto it = g_instanceStates.find(self);
        if (it != g_instanceStates.end()) st = it->second;
        ReleaseSRWLockShared(&g_stateLock);
    }

    if (st.gpuDone) {
        if (prog) {
            auto* p = static_cast<int32_t*>(prog);
            p[0] = 1; p[1] = 1;
            p[2] = 0; p[3] = 0; p[4] = 0; p[5] = 0;
        }
        return 0;
    }

    if (ShouldUseGpuForSlot(Idx) && EnsureGpuDllLoaded()) {
        NativePassRequest req{};
        req.structSize     = sizeof(req);
        req.passKind       = static_cast<uint32_t>(g_slots[Idx].kind);
        req.passObj        = self;
        req.progress       = prog;
        req.ctx            = ctx;
        req.hostApi        = &g_hostApi;
        req.colorFilterVts = &g_colorFilterVts;

        if (g_pfnExecute(&req) != 0) {
            AcquireSRWLockExclusive(&g_stateLock);
            g_instanceStates[self] = PassInstanceState{ false, true };
            ReleaseSRWLockExclusive(&g_stateLock);
            return 0;
        }
    }

    // Clean CPU fallback: if Prepare was deferred, run original Prepare once before original ExecuteStep!
    if (st.deferredPrepare) {
        {
            AcquireSRWLockExclusive(&g_stateLock);
            g_instanceStates[self] = PassInstanceState{ false, false };
            ReleaseSRWLockExclusive(&g_stateLock);
        }
        g_slots[Idx].origPrepare(self, ctx);
    }
    return g_slots[Idx].origExecute(self, prog, ctx);
}

struct HookFnQuad {
    void* dtor;
    void* prepare;
    void* reset;
    void* exec;
};

#define MAKE_QUAD(I) { reinterpret_cast<void*>(&HookDtor<I>), reinterpret_cast<void*>(&HookPrepare<I>), reinterpret_cast<void*>(&HookReset<I>), reinterpret_cast<void*>(&HookExecuteStep<I>) }
static const HookFnQuad kHookQuads[kSlotCount] = {
    MAKE_QUAD(0),  MAKE_QUAD(1),  MAKE_QUAD(2),  MAKE_QUAD(3),  MAKE_QUAD(4),
    MAKE_QUAD(5),  MAKE_QUAD(6),  MAKE_QUAD(7),  MAKE_QUAD(8),  MAKE_QUAD(9),
    MAKE_QUAD(10), MAKE_QUAD(11), MAKE_QUAD(12), MAKE_QUAD(13), MAKE_QUAD(14),
};
#undef MAKE_QUAD

static bool PatchVtableSlots(void** vt, void* s0, void* s1, void* s2, void* s3) {
    DWORD oldProt = 0;
    if (!CspVirtualProtect(vt, 4 * sizeof(void*), PAGE_READWRITE, &oldProt)) return false;
    vt[0] = s0;
    vt[1] = s1;
    vt[2] = s2;
    vt[3] = s3;
    DWORD ignored = 0;
    CspVirtualProtect(vt, 4 * sizeof(void*), oldProt, &ignored);
    return true;
}

} // namespace

bool Initialize(HMODULE companionModule, unsigned char* hostBase, const wchar_t* iniPath) {
    if (g_active.load(std::memory_order_acquire)) return true;
    if (!companionModule || !hostBase) return false;

    const bool iniEnabled = !iniPath || (GetPrivateProfileIntW(L"FilterPlus", L"NativePassGpu", 1, iniPath) != 0);
    g_enabled.store(iniEnabled, std::memory_order_release);

    // Resolve SmoothFilter_NativePasses.dll right next to CSPPlusCore.dll
    wchar_t modPath[32768]{};
    const DWORD n = GetModuleFileNameW(companionModule, modPath, 32768);
    if (n > 0 && n < 32700) {
        wchar_t* slash = wcsrchr(modPath, L'\\');
        if (slash) {
            slash[1] = L'\0';
            std::wstring candidate(modPath);
            candidate += L"SmoothFilter_NativePasses.dll";
            if (GetFileAttributesW(candidate.c_str()) != INVALID_FILE_ATTRIBUTES) {
                g_gpuDllPath = std::move(candidate);
            }
        }
    }
    if (g_gpuDllPath.empty()) {
        CspIdleLog("NativeFilterPassModule: SmoothFilter_NativePasses.dll absent next to CSPPlusCore.dll; hooks skipped.");
        return false;
    }

    PeImageView pe{};
    if (!pe.Parse(hostBase)) {
        CspIdleLog("NativeFilterPassModule: failed to parse host PE sections.");
        return false;
    }

    // Discover the 5 PWRasterColorFilter vtables via RTTI
    g_colorFilterVts.vtIdentity            = FindVtableByRtti(pe, ".?AVPWIdentityColorFilter@Planeswalker@@");
    g_colorFilterVts.vtLookupTable         = FindVtableByRtti(pe, ".?AVPWLookupTableColorFilter@Planeswalker@@");
    g_colorFilterVts.vtHsv                 = FindVtableByRtti(pe, ".?AVPWHSVColorFilter@Planeswalker@@");
    g_colorFilterVts.vtSepia               = FindVtableByRtti(pe, ".?AVPWSepiaColorFilter@Planeswalker@@");
    g_colorFilterVts.vtChromaticAdaptation = FindVtableByRtti(pe, ".?AVPWChromaticAdaptationTransformColorFilter@Planeswalker@@");

    // Discover all PWRasterFilterPass vtables via RTTI
    for (size_t i = 0; i < kSlotCount; ++i) {
        g_slots[i].vtable = FindVtableByRtti(pe, g_slots[i].rttiName);
    }

    if (!g_slots[0].vtable || !g_colorFilterVts.vtLookupTable) {
        CspIdleLog("NativeFilterPassModule: PWColorFilterPass / PWLookupTableColorFilter RTTI not found.");
        return false;
    }

    if (!ResolveHostOffscreenApi(
            pe,
            g_slots[0].vtable,
            const_cast<void**>(static_cast<void* const*>(g_colorFilterVts.vtLookupTable)),
            g_hostApi)) {
        CspIdleLog("NativeFilterPassModule: dynamic zero-RVA PWVOffscreenAccessor resolution failed; CPU fallback active.");
        return false;
    }

    int installed = 0;
    std::string names;
    for (size_t i = 0; i < kSlotCount; ++i) {
        auto& s = g_slots[i];
        if (!s.vtable || !s.gpuImplemented) continue;
        s.origDtor    = reinterpret_cast<PFN_Dtor>(s.vtable[0]);
        s.origPrepare = reinterpret_cast<PFN_Prepare>(s.vtable[1]);
        s.origReset   = reinterpret_cast<PFN_Reset>(s.vtable[2]);
        s.origExecute = reinterpret_cast<PFN_ExecuteStep>(s.vtable[3]);
        if (PatchVtableSlots(s.vtable, kHookQuads[i].dtor, kHookQuads[i].prepare, kHookQuads[i].reset, kHookQuads[i].exec)) {
            s.installed = true;
            ++installed;
            if (!names.empty()) names += ",";
            names += s.shortName;
        }
    }

    g_installedCount = installed;
    g_active.store(installed > 0, std::memory_order_release);

    char msg[512];
    sprintf_s(msg, "NativeFilterPassModule: installed %d RTTI vtable GPU hooks (enabled=%d, passes=[%s]).",
              installed, iniEnabled ? 1 : 0, names.c_str());
    CspIdleLog(msg);
    return installed > 0;
}

void Shutdown() noexcept {
    g_active.store(false, std::memory_order_release);
    for (size_t i = 0; i < kSlotCount; ++i) {
        auto& s = g_slots[i];
        if (s.installed && s.vtable) {
            PatchVtableSlots(
                s.vtable,
                reinterpret_cast<void*>(s.origDtor),
                reinterpret_cast<void*>(s.origPrepare),
                reinterpret_cast<void*>(s.origReset),
                reinterpret_cast<void*>(s.origExecute));
            s.installed = false;
        }
    }
    g_installedCount = 0;
    AcquireSRWLockExclusive(&g_stateLock);
    g_instanceStates.clear();
    ReleaseSRWLockExclusive(&g_stateLock);

    AcquireSRWLockExclusive(&g_dllLock);
    if (g_pfnShutdown) {
        g_pfnShutdown();
    }
    g_pfnExecute = nullptr;
    g_pfnShutdown = nullptr;
    g_dllLoadAttempted = false;
    ReleaseSRWLockExclusive(&g_dllLock);
}

bool IsActive() noexcept {
    return g_active.load(std::memory_order_acquire);
}

int InstalledHookCount() noexcept {
    return g_installedCount;
}

} // namespace NativeFilterPassModule
