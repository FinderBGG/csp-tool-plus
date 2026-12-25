#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "TestAssert.h"
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

// Mock runtime helpers so we can include and test production TonalSmoothModule.cpp directly.
void CspIdleLog(const char* s) { (void)s; }
extern "C" BOOL WINAPI CspVirtualProtect(LPVOID a, SIZE_T sz, DWORD fl, PDWORD oldFl) {
    return VirtualProtect(a, sz, fl, oldFl);
}

#include "TonalSmoothModule.cpp"

namespace {

static bool LoadPeImageMapped(const wchar_t* path, std::vector<uint8_t>& outImg) {
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    GetFileSizeEx(f, &sz);
    std::vector<uint8_t> raw(static_cast<size_t>(sz.QuadPart));
    DWORD rd = 0;
    const bool ok = ReadFile(f, raw.data(), static_cast<DWORD>(raw.size()), &rd, nullptr) && rd == raw.size();
    CloseHandle(f);
    if (!ok) return false;

    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(raw.data());
    const auto* nt  = reinterpret_cast<const IMAGE_NT_HEADERS64*>(raw.data() + dos->e_lfanew);
    outImg.assign(nt->OptionalHeader.SizeOfImage, 0u);
    std::memcpy(outImg.data(), raw.data(), nt->OptionalHeader.SizeOfHeaders);
    const auto* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        if (sec->SizeOfRawData > 0 && sec->PointerToRawData + sec->SizeOfRawData <= raw.size() &&
            sec->VirtualAddress + sec->SizeOfRawData <= outImg.size()) {
            std::memcpy(outImg.data() + sec->VirtualAddress, raw.data() + sec->PointerToRawData, sec->SizeOfRawData);
        }
    }

    // Relocate 64-bit absolute pointers inside .rdata to match live ASLR process image layout.
    const uint64_t origBase = nt->OptionalHeader.ImageBase;
    const uint64_t origEnd  = origBase + nt->OptionalHeader.SizeOfImage;
    const uint64_t newBase  = reinterpret_cast<uint64_t>(outImg.data());
    sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        char name[9]{};
        std::memcpy(name, sec->Name, 8);
        if (std::strcmp(name, ".rdata") == 0) {
            uint8_t* p = outImg.data() + sec->VirtualAddress;
            const size_t n = sec->SizeOfRawData & ~size_t(7);
            for (size_t off = 0; off < n; off += 8) {
                uint64_t v = 0;
                std::memcpy(&v, p + off, 8);
                if (v >= origBase && v < origEnd) {
                    v = (v - origBase) + newBase;
                    std::memcpy(p + off, &v, 8);
                }
            }
        }
    }
    return true;
}

static bool ReadPeFileVersion(const std::vector<uint8_t>& img, uint16_t& majorOut, uint16_t& minorOut) {
    if (img.size() < sizeof(IMAGE_DOS_HEADER)) return false;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(img.data());
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || static_cast<size_t>(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS64) > img.size()) {
        return false;
    }
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(img.data() + dos->e_lfanew);
    const auto& rsrcDir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_RESOURCE];
    if (rsrcDir.VirtualAddress == 0 || rsrcDir.Size < sizeof(VS_FIXEDFILEINFO) ||
        static_cast<size_t>(rsrcDir.VirtualAddress) + rsrcDir.Size > img.size()) {
        return false;
    }
    const uint8_t* base = img.data() + rsrcDir.VirtualAddress;
    const size_t limit = rsrcDir.Size - sizeof(VS_FIXEDFILEINFO);
    for (size_t off = 0; off <= limit; off += 4) {
        VS_FIXEDFILEINFO fi{};
        std::memcpy(&fi, base + off, sizeof(fi));
        if (fi.dwSignature == 0xFEEF04BDu && fi.dwStrucVersion == 0x00010000u) {
            majorOut = static_cast<uint16_t>((fi.dwFileVersionMS >> 16) & 0xFFFFu);
            minorOut = static_cast<uint16_t>(fi.dwFileVersionMS & 0xFFFFu);
            return true;
        }
    }
    return false;
}

static void TestDualHostDecoderIfPresent() {
    struct HostSpec {
        const char* label;
        const wchar_t* path;
        bool forceV2Dispatch;
    };
    const HostSpec hosts[] = {
        { "UDM 4.0.5", L"E:\\Unicorn\\UDMPaint\\UDMPaintPRO.exe", true },
        { "CSP",       L"C:\\Program Files\\CELSYS\\CLIP STUDIO 1.5\\CLIP STUDIO PAINT\\CLIPStudioPaint.exe", false },
    };
    for (const auto& h : hosts) {
        std::vector<uint8_t> img;
        if (!LoadPeImageMapped(h.path, img)) continue;
        uint16_t maj = 0, min = 0;
        const bool haveVer = ReadPeFileVersion(img, maj, min);
        const bool isUdm = h.forceV2Dispatch;
        const bool isCsp50x51x = !isUdm && haveVer && maj == 5u && min < 2u;
        TonalSmoothModule::ResolvedTargets t{};
        const bool ok = TonalSmoothModule::ResolveHostTargets(img.data(), t);
        CSPPLUS_REQUIRE(ok);
        CSPPLUS_REQUIRE(t.rvaDirectLevelsCallback != 0);
        CSPPLUS_REQUIRE(t.rvaDirectLevelsDelayData != 0);
        CSPPLUS_REQUIRE(t.rvaGetEventType != 0);
        CSPPLUS_REQUIRE(t.rvaGetAtomId != 0);
        CSPPLUS_REQUIRE(t.rvaIsTimerEvent != 0);
        CSPPLUS_REQUIRE(t.rvaLevelsChangeAtomGlobal != 0);
        CSPPLUS_REQUIRE(t.rvaGradientParamImm50 != 0 && img[t.rvaGradientParamImm50] == 0x32u);
        CSPPLUS_REQUIRE(t.rvaGradientFrameImm50 != 0 && img[t.rvaGradientFrameImm50] == 0x32u);
        CSPPLUS_REQUIRE(t.rvaColorTransferParamImm50 != 0 && img[t.rvaColorTransferParamImm50] == 0x32u);
        CSPPLUS_REQUIRE(t.rvaColorTransferFrameImm50 != 0 && img[t.rvaColorTransferFrameImm50] == 0x32u);
        CSPPLUS_REQUIRE(t.rvaAdjLayerDispatcher != 0);
        if (isUdm) {
            CSPPLUS_REQUIRE(t.rvaUdmCanvasDispatch != 0);
        } else if (isCsp50x51x) {
            CSPPLUS_REQUIRE(t.rvaCspCanvasDispatch4 != 0);
        } else {
            CSPPLUS_REQUIRE(t.rvaCanvasViewVtable != 0 && t.canvasRequestSlotOffset == 0x3c0u);
        }
    }
}

// Synthetic hook tests for DirectLevels 16ms frame pacing + AdjLayerDispatcher 10ms->1ms scope isolation
struct FakeEvent { uintptr_t pad = 0; uint32_t type = 0; };
static uint32_t gFakeChangeAtom = 0x101u;
static uint32_t gFakeTimerType  = 0x202u;
static int gFakeLevelsCalls = 0;
static int gFakeLevelsRenderCalls = 0;
static int64_t gLastCanvasDurNs = 0;

static uint32_t FakeGetEventType(void* ev) { return static_cast<FakeEvent*>(ev)->type; }
static uint32_t FakeGetAtomId(void* g) { return *static_cast<uint32_t*>(g); }
static int FakeIsTimerEvent(uint32_t t) { return t == gFakeTimerType ? 1 : 0; }

static int64_t FakeOrigDirectLevels(void* work, void* ev) {
    ++gFakeLevelsCalls;
    auto* wb = static_cast<uint8_t*>(work);
    const uint32_t t = static_cast<FakeEvent*>(ev)->type;
    if (t == gFakeChangeAtom) {
        int32_t dirty = 1;
        int64_t ts = 123456;
        std::memcpy(wb + 0x190, &dirty, 4);
        std::memcpy(wb + 0x20, &ts, 8);
    } else if (t == gFakeTimerType) {
        int32_t dirty = 0;
        std::memcpy(wb + 0x190, &dirty, 4);
        ++gFakeLevelsRenderCalls;
    }
    return 1;
}

static void FakeOrigUdmCanvas(void*, void*, void* dur) {
    std::memcpy(&gLastCanvasDurNs, static_cast<uint8_t*>(dur) + 8, 8);
}

static void FakeOrigCspCanvas(void*, void*, void* dur, int32_t) {
    std::memcpy(&gLastCanvasDurNs, static_cast<uint8_t*>(dur) + 8, 8);
}

static int64_t FakeOrigAdjDisp(void*, void*, int32_t mode) {
    alignas(8) uint8_t dur[16]{};
    int64_t tenMs = 10000000LL;
    std::memcpy(dur + 8, &tenMs, 8);
    if (mode == 0) TonalSmoothModule::HookUdmCanvasDispatch(nullptr, nullptr, dur);
    else TonalSmoothModule::HookCspCanvasRequestV4(nullptr, nullptr, dur, 0);
    // Caller's duration buffer MUST still read 10ms after HookUdmCanvasDispatch restores it!
    int64_t afterNs = 0;
    std::memcpy(&afterNs, dur + 8, 8);
    CSPPLUS_REQUIRE(afterNs == 10000000LL);
    return 1;
}

static void TestRuntimeHooksAndPatches() {
    using namespace TonalSmoothModule;

    // 1. Test writable .data LevelsDelay + 1-byte immediate patches toggle & restore
    uint32_t fakeDelay = 200u;
    uint8_t fakeImmBuf[4] = { 0x32u, 0x32u, 0x32u, 0x32u };
    g_levelsDelayPtr = &fakeDelay;
    g_levelsDelayOrig = 200u;
    g_levelsDelayPatched = false;
    g_immPatchCount = 4;
    for (int i = 0; i < 4; ++i) g_immPatches[i] = { &fakeImmBuf[i], 0x32u, 0x01u, false };
    g_available.store(true);
    g_shuttingDown.store(false);

    { const bool _csp_ok = static_cast<bool>(SetEnabled(true)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SetEnabled(true)"); }
    CSPPLUS_REQUIRE(fakeDelay == 0u);
    for (int i = 0; i < 4; ++i) CSPPLUS_REQUIRE(fakeImmBuf[i] == 0x01u);
    { const bool _csp_ok = static_cast<bool>(SetEnabled(false)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SetEnabled(false)"); }
    CSPPLUS_REQUIRE(fakeDelay == 200u);
    for (int i = 0; i < 4; ++i) CSPPLUS_REQUIRE(fakeImmBuf[i] == 0x32u);
    { const bool _csp_ok = static_cast<bool>(SetEnabled(true)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SetEnabled(true)"); }
    CSPPLUS_REQUIRE(fakeDelay == 0u);

    // 2. Test DirectLevels 16ms immediate trigger + preview-off respect
    g_origDirectLevels = FakeOrigDirectLevels;
    g_getEventType = FakeGetEventType;
    g_getAtomId = FakeGetAtomId;
    g_isTimerEvent = FakeIsTimerEvent;
    g_levelsChangeAtomGlobal = &gFakeChangeAtom;
    g_observedTimerEventType.store(0);
    tl_levelsThrottle = {};

    alignas(16) uint8_t work[0x200]{};
    int32_t previewOn = 1;
    void* fakeHandler = reinterpret_cast<void*>(0x1234);
    std::memcpy(work + 0x00, &previewOn, 4);
    std::memcpy(work + 0x30, &fakeHandler, sizeof(fakeHandler));

    // First real timer tick teaches HookDirectLevels the dynamic timer event type
    FakeEvent timerEv{ 0, gFakeTimerType };
    HookDirectLevels(work, &timerEv);
    CSPPLUS_REQUIRE(g_observedTimerEventType.load() == gFakeTimerType);
    CSPPLUS_REQUIRE(gFakeLevelsRenderCalls == 1);

    // Within 16ms of last frame -> coalesced (does NOT double-render synchronously)
    FakeEvent changeEv{ 0, gFakeChangeAtom };
    HookDirectLevels(work, &changeEv);
    CSPPLUS_REQUIRE(gFakeLevelsRenderCalls == 1);

    // After >= 16ms -> immediately triggers synthetic timer frame!
    tl_levelsThrottle.lastFrameMs -= 20ULL;
    HookDirectLevels(work, &changeEv);
    CSPPLUS_REQUIRE(gFakeLevelsRenderCalls == 2);

    // With preview unchecked (0) -> MUST NOT trigger forced render!
    int32_t previewOff = 0;
    std::memcpy(work + 0x00, &previewOff, 4);
    tl_levelsThrottle.lastFrameMs -= 20ULL;
    HookDirectLevels(work, &changeEv);
    CSPPLUS_REQUIRE(gFakeLevelsRenderCalls == 2);

    // 3. Test AdjLayerDispatcher 10ms -> 1ms scope isolation (UDM + CSP521)
    g_origAdjLayerDisp = FakeOrigAdjDisp;
    g_origUdmCanvasDispatch = FakeOrigUdmCanvas;
    g_origCspCanvasRequestV4 = FakeOrigCspCanvas;

    // Outside modal -> MUST preserve 10ms untouched (for TransformPreview & normal drawing!)
    alignas(8) uint8_t dur[16]{};
    int64_t tenMs = 10000000LL;
    std::memcpy(dur + 8, &tenMs, 8);
    gLastCanvasDurNs = 0;
    HookUdmCanvasDispatch(nullptr, nullptr, dur);
    CSPPLUS_REQUIRE(gLastCanvasDurNs == 10000000LL);
    gLastCanvasDurNs = 0;
    HookCspCanvasRequestV4(nullptr, nullptr, dur, 0);
    CSPPLUS_REQUIRE(gLastCanvasDurNs == 10000000LL);

    // Inside AdjLayerDispatcher when enabled -> shortens 10ms -> 1ms!
    gLastCanvasDurNs = 0;
    HookAdjLayerDispatcher(nullptr, nullptr, 0);
    CSPPLUS_REQUIRE(gLastCanvasDurNs == 1000000LL);
    gLastCanvasDurNs = 0;
    HookAdjLayerDispatcher(nullptr, nullptr, 1);
    CSPPLUS_REQUIRE(gLastCanvasDurNs == 1000000LL);

    // Inside AdjLayerDispatcher when disabled -> preserves 10ms!
    SetEnabled(false);
    gLastCanvasDurNs = 0;
    HookAdjLayerDispatcher(nullptr, nullptr, 0);
    CSPPLUS_REQUIRE(gLastCanvasDurNs == 10000000LL);
    gLastCanvasDurNs = 0;
    HookAdjLayerDispatcher(nullptr, nullptr, 1);
    CSPPLUS_REQUIRE(gLastCanvasDurNs == 10000000LL);

    // Clean shutdown restores everything
    SetEnabled(true);
    Shutdown();
    CSPPLUS_REQUIRE(fakeDelay == 200u);
    for (int i = 0; i < 4; ++i) CSPPLUS_REQUIRE(fakeImmBuf[i] == 0x32u);
}

} // namespace

int main() {
    TestDualHostDecoderIfPresent();
    TestRuntimeHooksAndPatches();
    std::printf("PASS tonal_smooth_tests: dual-host zero-RVA decoder (UDM 4.0.5 + CSP 5.2.1), DirectLevels 200ms->0 + 16ms trigger, GradientMap & ColorTransfer 50ms->1ms, AdjLayer 10ms->1ms scope isolation & clean restore\n");
    return 0;
}
