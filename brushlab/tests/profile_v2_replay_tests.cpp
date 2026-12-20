// Comprehensive C++ Unit + Real-PE Replay Tests for BrushLab HostProfileV2 Integration.
// Verifies:
//   1. JSON parser, schema/ABI/SHA-256/verified validation, candidate selection precedence
//   2. All 5 GuardKinds (Prologue + chained, PatchSite, OffsetInsn disp8/disp32, CallSite, DataRef)
//   3. Dynamic CSPMODVP.dll absence safety & unknown-host refusal
//   4. Real-PE replay against BOTH CSP 5.1.5.0 AND CSP 5.2.0.0 CLIPStudioPaint.exe on disk:
//      - 100% of all 68 guards + all vtable/COL/RTTI structural invariants PASS
//      - Exhaustive single-byte tamper rejection across all 68 guards & vtable slots
//      - Cross-version spoofed-hash guard rejection & chained 0xE9 MinHook acceptance

#include "BrushHostProfileV2.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {

int gPassed = 0;
int gFailed = 0;

void Check(bool cond, const char* msg) {
    if (cond) {
        ++gPassed;
    } else {
        ++gFailed;
        std::fprintf(stderr, "[FAIL] %s\n", msg);
    }
}

std::string ReadWholeFile(const char* path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

std::string ReplaceAll(std::string s, const std::string& from, const std::string& to) {
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
    return s;
}

struct MappedPeImage {
    std::vector<uint8_t> image;
    uintptr_t peImageBase = 0;
    uint32_t sizeOfImage = 0;
    uint32_t timeDateStamp = 0;

    bool LoadFromFile(const wchar_t* path) {
        HANDLE h = CreateFileW(path, GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (h == INVALID_HANDLE_VALUE) return false;
        LARGE_INTEGER sz{};
        if (!GetFileSizeEx(h, &sz) || sz.QuadPart <= 0x200) {
            CloseHandle(h);
            return false;
        }
        std::vector<uint8_t> raw(static_cast<size_t>(sz.QuadPart));
        size_t done = 0;
        while (done < raw.size()) {
            DWORD got = 0;
            const DWORD chunk = static_cast<DWORD>(std::min<size_t>(raw.size() - done, 4u << 20));
            if (!ReadFile(h, raw.data() + done, chunk, &got, nullptr) || !got) {
                CloseHandle(h);
                return false;
            }
            done += got;
        }
        CloseHandle(h);

        if (raw.size() < sizeof(IMAGE_DOS_HEADER)) return false;
        IMAGE_DOS_HEADER dos{};
        std::memcpy(&dos, raw.data(), sizeof(dos));
        if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew <= 0 ||
            static_cast<size_t>(dos.e_lfanew) + sizeof(IMAGE_NT_HEADERS64) > raw.size()) {
            return false;
        }
        IMAGE_NT_HEADERS64 nt{};
        std::memcpy(&nt, raw.data() + dos.e_lfanew, sizeof(nt));
        if (nt.Signature != IMAGE_NT_SIGNATURE ||
            nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
            return false;
        }
        sizeOfImage = nt.OptionalHeader.SizeOfImage;
        peImageBase = static_cast<uintptr_t>(nt.OptionalHeader.ImageBase);
        timeDateStamp = nt.FileHeader.TimeDateStamp;
        if (sizeOfImage < nt.OptionalHeader.SizeOfHeaders || sizeOfImage > 512u * 1024u * 1024u) {
            return false;
        }
        image.assign(sizeOfImage, 0);
        const size_t hdrCopy = std::min<size_t>(nt.OptionalHeader.SizeOfHeaders, raw.size());
        std::memcpy(image.data(), raw.data(), hdrCopy);

        const size_t secTableOff = static_cast<size_t>(dos.e_lfanew) +
            offsetof(IMAGE_NT_HEADERS64, OptionalHeader) + nt.FileHeader.SizeOfOptionalHeader;
        const uint16_t numSec = nt.FileHeader.NumberOfSections;
        if (secTableOff + static_cast<size_t>(numSec) * sizeof(IMAGE_SECTION_HEADER) > raw.size()) {
            return false;
        }
        for (uint16_t i = 0; i < numSec; ++i) {
            IMAGE_SECTION_HEADER sec{};
            std::memcpy(&sec, raw.data() + secTableOff + i * sizeof(IMAGE_SECTION_HEADER), sizeof(sec));
            if (!sec.SizeOfRawData || !sec.PointerToRawData) continue;
            if (sec.PointerToRawData >= raw.size() || sec.VirtualAddress >= sizeOfImage) continue;
            const size_t maxRaw = raw.size() - sec.PointerToRawData;
            const size_t maxVirt = sizeOfImage - sec.VirtualAddress;
            const size_t copyLen = std::min<size_t>(sec.SizeOfRawData, std::min(maxRaw, maxVirt));
            std::memcpy(image.data() + sec.VirtualAddress, raw.data() + sec.PointerToRawData, copyLen);
        }
        return true;
    }

    uintptr_t Base() const noexcept { return reinterpret_cast<uintptr_t>(image.data()); }

    BrushLabProfileV2::MemReaderFn Reader() const {
        const uint8_t* ptr = image.data();
        const size_t sz = image.size();
        const uintptr_t base = reinterpret_cast<uintptr_t>(ptr);
        return [ptr, sz, base](uintptr_t addr, void* out, size_t len) noexcept -> bool {
            if (!out || !len || addr < base) return false;
            const size_t off = static_cast<size_t>(addr - base);
            if (off > sz || len > sz - off) return false;
            std::memcpy(out, ptr + off, len);
            return true;
        };
    }
};

void TestBuiltin515ProfileComplete() {
    std::printf("[TEST] Builtin 5.1.5 profile completeness...\n");
    const auto p = BrushLabProfileV2::MakeBuiltin515Profile();
    Check(p.source == CspProfileV2::ProfileSource::Builtin, "builtin source");
    Check(p.verified, "builtin verified");
    Check(p.hostSha256 == BrushHostProfile::HostSha256, "builtin sha256");
    Check(p.hostSha256Bytes == BrushHostProfile::HostSha256Bytes, "builtin sha256 bytes");
    Check(p.imageSize == BrushHostProfile::ImageSize, "builtin imageSize");
    Check(p.timeDateStamp == BrushHostProfile::TimeDateStamp, "builtin timeDateStamp");
    Check(p.guards.size() == 21, "builtin VRAM guard count == 21");
    Check(p.iat.DispatchMessageW == BrushHostProfile::Iat::Slot_DispatchMessageW, "builtin IAT DispatchMessageW");
    Check(p.paint.Root == BrushHostProfile::Paint::Root, "builtin Paint.Root");
    Check(p.stylus.WintabOnMessage == BrushHostProfile::Stylus::WintabOnMessage, "builtin Stylus.WintabOnMessage");
    Check(p.queue.EnqueueReturns[7] == BrushHostProfile::Queue::EnqueueReturns[7], "builtin Queue.EnqueueReturns[7]");
}

void TestSyntheticGuardKinds() {
    std::printf("[TEST] All 5 GuardKinds + chained 0xE9 + tamper rejection...\n");
    std::vector<uint8_t> buf(0x4000, 0xCC);
    const uintptr_t base = reinterpret_cast<uintptr_t>(buf.data());
    auto reader = [&](uintptr_t addr, void* out, size_t len) noexcept -> bool {
        if (addr < base) return false;
        const size_t off = static_cast<size_t>(addr - base);
        if (off > buf.size() || len > buf.size() - off) return false;
        std::memcpy(out, buf.data() + off, len);
        return true;
    };

    // 1. Prologue (normal)
    const uint8_t pro[16] = {0x48,0x89,0x5c,0x24,0x08,0x57,0x48,0x83,0xec,0x30,0x8b,0xfa,0x48,0x8b,0xd9,0x48};
    std::memcpy(buf.data() + 0x100, pro, 16);
    BrushLabProfileV2::BrushGuardEntry gPro{};
    gPro.symbol = "Test.Prologue";
    gPro.spec.rva = 0x100;
    gPro.spec.kind = CspProfileV2::GuardKind::Prologue;
    Check(BrushLabProfileV2::ParsePatternString("48 89 5c 24 08 57 48 83 ec 30 8b fa 48 8b d9 48",
        gPro.spec.bytes, gPro.spec.mask, gPro.spec.len), "parse prologue pattern");
    Check(BrushLabProfileV2::VerifyGuard(base, gPro, reader), "prologue exact match");
    buf[0x100] ^= 1;
    Check(!BrushLabProfileV2::VerifyGuard(base, gPro, reader), "prologue tamper byte 0 rejected");
    buf[0x100] ^= 1;

    // 2. Prologue (chained == true)
    BrushLabProfileV2::BrushGuardEntry gChained = gPro;
    gChained.symbol = "Test.Chained";
    gChained.chained = true;
    Check(BrushLabProfileV2::VerifyGuard(base, gChained, reader), "chained untouched passes");
    buf[0x100] = 0xE9; buf[0x101] = 0x11; buf[0x102] = 0x22; buf[0x103] = 0x33; buf[0x104] = 0x44;
    Check(BrushLabProfileV2::VerifyGuard(base, gChained, reader), "chained 0xE9 detour passes");
    buf[0x105] ^= 1;
    Check(!BrushLabProfileV2::VerifyGuard(base, gChained, reader), "chained tail tamper rejected");
    buf[0x105] ^= 1;
    buf[0x100] = 0xEB; // non-E9 jump must fail!
    Check(!BrushLabProfileV2::VerifyGuard(base, gChained, reader), "chained non-E9 byte0 rejected");
    std::memcpy(buf.data() + 0x100, pro, 16);

    // 3. PatchSite (with wildcard)
    const uint8_t ps[6] = {0x0F, 0x84, 0x12, 0x34, 0x00, 0x00};
    std::memcpy(buf.data() + 0x200, ps, 6);
    BrushLabProfileV2::BrushGuardEntry gPs{};
    gPs.spec.rva = 0x200;
    gPs.spec.kind = CspProfileV2::GuardKind::PatchSite;
    Check(BrushLabProfileV2::ParsePatternString("0f 84 ?? ?? 00 00", gPs.spec.bytes, gPs.spec.mask, gPs.spec.len), "parse patchSite");
    Check(BrushLabProfileV2::VerifyGuard(base, gPs, reader), "patchSite match");
    buf[0x201] = 0x85;
    Check(!BrushLabProfileV2::VerifyGuard(base, gPs, reader), "patchSite tamper rejected");

    // 4. OffsetInsn (disp8 + disp32)
    const uint8_t off8[3] = {0x8b, 0x41, 0x28};
    std::memcpy(buf.data() + 0x300, off8, 3);
    BrushLabProfileV2::BrushGuardEntry gOff8{};
    gOff8.spec.rva = 0x300;
    gOff8.spec.kind = CspProfileV2::GuardKind::OffsetInsn;
    gOff8.spec.dispOffset = 2; gOff8.spec.dispSize = 1; gOff8.spec.expectedDisp = 0x28;
    Check(BrushLabProfileV2::ParsePatternString("8b 41 ??", gOff8.spec.bytes, gOff8.spec.mask, gOff8.spec.len), "parse off8");
    Check(BrushLabProfileV2::VerifyGuard(base, gOff8, reader), "offsetInsn disp8 match");
    buf[0x302] = 0x2C;
    Check(!BrushLabProfileV2::VerifyGuard(base, gOff8, reader), "offsetInsn disp8 wrong disp rejected");

    // 5. CallSite (e8 rel32 -> 0x1000 from 0x400, next = 0x405, rel = 0xBFB)
    const uint8_t callInsn[5] = {0xE8, 0xFB, 0x0B, 0x00, 0x00};
    std::memcpy(buf.data() + 0x400, callInsn, 5);
    BrushLabProfileV2::BrushGuardEntry gCall{};
    gCall.spec.rva = 0x400;
    gCall.spec.kind = CspProfileV2::GuardKind::CallSite;
    gCall.spec.dispOffset = 1; gCall.spec.insnLen = 5; gCall.spec.expectedTargetRva = 0x1000;
    Check(BrushLabProfileV2::ParsePatternString("e8 ?? ?? ?? ??", gCall.spec.bytes, gCall.spec.mask, gCall.spec.len), "parse callSite");
    Check(BrushLabProfileV2::VerifyGuard(base, gCall, reader), "callSite target match");
    buf[0x401] = 0xFC;
    Check(!BrushLabProfileV2::VerifyGuard(base, gCall, reader), "callSite wrong target rejected");

    // 6. DataRef (48 83 3d rel32 00 -> target 0x2000 from 0x500, insnLen=8, next=0x508, rel=0x1AF8)
    const uint8_t drInsn[8] = {0x48, 0x83, 0x3D, 0xF8, 0x1A, 0x00, 0x00, 0x00};
    std::memcpy(buf.data() + 0x500, drInsn, 8);
    BrushLabProfileV2::BrushGuardEntry gDr{};
    gDr.spec.rva = 0x500;
    gDr.spec.kind = CspProfileV2::GuardKind::DataRef;
    gDr.spec.dispOffset = 3; gDr.spec.insnLen = 8; gDr.spec.expectedTargetRva = 0x2000;
    Check(BrushLabProfileV2::ParsePatternString("48 83 3d ?? ?? ?? ?? 00", gDr.spec.bytes, gDr.spec.mask, gDr.spec.len), "parse dataRef");
    Check(BrushLabProfileV2::VerifyGuard(base, gDr, reader), "dataRef target match");
    buf[0x503] ^= 1;
    Check(!BrushLabProfileV2::VerifyGuard(base, gDr, reader), "dataRef wrong target rejected");
}

void TestDynamicVpAbsentAndUnknownHostRefusal() {
    std::printf("[TEST] Dynamic CSPMODVP absence & unknown host refusal...\n");
    Check(BrushLabProfileV2::QuerySharedView() == nullptr, "no CSPMODVP loaded -> QuerySharedView nullptr");
    Check(!BrushLabProfileV2::IsStageBlockedBySafeMode(), "no CSPMODVP loaded -> not safe-mode blocked");
    BrushLabProfileV2::NotifyStageEnter(); // must not crash
    Check(!BrushLabProfileV2::EnsureHostAllowed(), "test executable refused as unknown host");
    Check(!BrushLabProfileV2::IsReady(), "IsReady false after unknown host refusal");
    Check(BrushLabProfileV2::Status() == CspProfileV2::ModuleStatus::ProfileMissing, "status == ProfileMissing for unknown host");
}

void TestJsonSelectionAndValidation(const std::string& validJson, const std::string& sha) {
    std::printf("[TEST] JSON validation & candidate selection precedence...\n");
    BrushLabProfileV2::BrushLabRuntimeProfile parsed;
    std::string err;

    // Wrong schemaVersion
    const std::string badSchema = ReplaceAll(validJson, "\"schemaVersion\": 2", "\"schemaVersion\": 99");
    Check(!BrushLabProfileV2::ParseBrushLabJson(badSchema.data(), badSchema.size(), sha,
        CspProfileV2::ProfileSource::InstallJson, "bad", parsed, &err), "wrong schemaVersion rejected");

    // ABI out of range
    const std::string badAbi = ReplaceAll(validJson, "\"minPluginAbi\": 2", "\"minPluginAbi\": 5");
    Check(!BrushLabProfileV2::ParseBrushLabJson(badAbi.data(), badAbi.size(), sha,
        CspProfileV2::ProfileSource::InstallJson, "badAbi", parsed, &err), "ABI out of range rejected");

    // Wrong SHA-256
    const std::string wrongSha(64, '0');
    Check(!BrushLabProfileV2::ParseBrushLabJson(validJson.data(), validJson.size(), wrongSha,
        CspProfileV2::ProfileSource::InstallJson, "wrongSha", parsed, &err), "SHA-256 mismatch rejected");

    // verified == false parses with verified=false, rejected by LoadAndVerifyFromJson
    const std::string unverified = ReplaceAll(validJson, "\"verified\": true", "\"verified\": false");
    Check(BrushLabProfileV2::ParseBrushLabJson(unverified.data(), unverified.size(), sha,
        CspProfileV2::ProfileSource::InstallJson, "unver", parsed, &err) && !parsed.verified,
        "verified:false parsed with verified==false");

    // Candidate precedence: rev 3 beats rev 1
    const std::string rev3 = ReplaceAll(validJson, "\"profileRevision\": 1", "\"profileRevision\": 3");
    const std::string rev2Force = ReplaceAll(
        ReplaceAll(validJson, "\"profileRevision\": 1", "\"profileRevision\": 2"),
        "\"maxPluginAbi\": 2,", "\"maxPluginAbi\": 2, \"forceOverride\": true,");

    {
        // S02 Production mode (default allowDevOverride=false): AppDataJson is blocked; InstallJson wins
        std::vector<BrushLabProfileV2::CandidateJson> cands = {
            {CspProfileV2::ProfileSource::InstallJson, false, "inst_rev1", validJson},
            {CspProfileV2::ProfileSource::AppDataJson, false, "app_rev3", rev3},
            {CspProfileV2::ProfileSource::InstallJson, false, "bad_abi", badAbi},
        };
        Check(BrushLabProfileV2::SelectBestCandidate(cands, sha, parsed, &err) &&
              parsed.source == CspProfileV2::ProfileSource::InstallJson && parsed.profilePathUtf8 == "inst_rev1",
              "production mode blocks AppDataJson & bad ABI, selects InstallJson");
        // Explicit dev override mode: highest profileRevision wins
        Check(BrushLabProfileV2::SelectBestCandidate(cands, sha, parsed, &err, true) &&
              parsed.profileRevision == 3 && parsed.profilePathUtf8 == "app_rev3",
              "dev override: highest profileRevision wins & bad ABI skipped");
    }
    {
        // Tie-break under explicit dev override: AppDataJson beats InstallJson at same revision
        std::vector<BrushLabProfileV2::CandidateJson> cands = {
            {CspProfileV2::ProfileSource::InstallJson, false, "inst_rev1", validJson},
            {CspProfileV2::ProfileSource::AppDataJson, false, "app_rev1", validJson},
        };
        Check(BrushLabProfileV2::SelectBestCandidate(cands, sha, parsed, &err, true) &&
              parsed.source == CspProfileV2::ProfileSource::AppDataJson,
              "dev override: AppDataJson wins tie over InstallJson");
    }
    {
        // Tie-break under explicit dev override: merged .json beats fragment .brushLab.json
        std::vector<BrushLabProfileV2::CandidateJson> cands = {
            {CspProfileV2::ProfileSource::AppDataJson, true, "frag", validJson},
            {CspProfileV2::ProfileSource::AppDataJson, false, "merged", validJson},
        };
        Check(!BrushLabProfileV2::SelectBestCandidate(cands, sha, parsed, &err, false),
              "production mode rejects AppData-only candidates");
        Check(BrushLabProfileV2::SelectBestCandidate(cands, sha, parsed, &err, true) &&
              parsed.profilePathUtf8 == "merged",
              "dev override: merged .json wins tie over .brushLab.json");
    }
    {
        // forceOverride wins over higher revision ONLY under explicit dev override
        std::vector<BrushLabProfileV2::CandidateJson> cands = {
            {CspProfileV2::ProfileSource::AppDataJson, false, "app_rev3", rev3},
            {CspProfileV2::ProfileSource::AppDataJson, false, "app_rev2_force", rev2Force},
        };
        Check(BrushLabProfileV2::SelectBestCandidate(cands, sha, parsed, &err, true) &&
              parsed.forceOverride && parsed.profileRevision == 2,
              "dev override: forceOverride beats higher non-override revision");
    }
}

void RunRealPeReplayTest(
    const char* label,
    const wchar_t* exePath,
    const char* fragPath,
    const char* expectedSha,
    bool compareAgainstBuiltin515,
    const std::string* otherVersionJson) {
    std::printf("[REPLAY] %s ...\n", label);

    std::string computedSha;
    std::array<uint8_t, 32> shaBytes{};
    Check(BrushLabProfileV2::ComputeFileSha256Hex(exePath, computedSha, &shaBytes), "ComputeFileSha256Hex succeeded");
    Check(computedSha == expectedSha, "real PE SHA-256 matches expected");

    MappedPeImage pe;
    Check(pe.LoadFromFile(exePath), "MappedPeImage loaded real PE sections");
    if (pe.image.empty()) return;

    const std::string jsonText = ReadWholeFile(fragPath);
    Check(!jsonText.empty(), "fragment JSON read from disk");

    BrushLabProfileV2::BrushLabRuntimeProfile prof;
    CspProfileV2::ModuleStatus st = CspProfileV2::ModuleStatus::Uninitialized;
    std::string err;
    const auto reader = pe.Reader();

    const bool loaded = BrushLabProfileV2::LoadAndVerifyFromJson(
        jsonText.data(), jsonText.size(), computedSha,
        pe.Base(), reader, prof, st, pe.peImageBase, &err);
    if (!loaded) {
        std::fprintf(stderr, "  LoadAndVerifyFromJson error (%s): %s\n", label, err.c_str());
    }
    Check(loaded && st == CspProfileV2::ModuleStatus::Ready, "real PE LoadAndVerifyFromJson PASS (100% guards + invariants)");
    Check(prof.verified, "real PE profile verified == true");
    Check(prof.guards.size() == 68, "real PE guard count == 68");
    Check(prof.allRvas.size() == 192, "real PE RVA map size == 192");
    Check(prof.imageSize == pe.sizeOfImage, "real PE imageSize exact match");
    Check(prof.timeDateStamp == pe.timeDateStamp, "real PE timeDateStamp exact match");

    if (compareAgainstBuiltin515) {
        const auto builtin = BrushLabProfileV2::MakeBuiltin515Profile();
        Check(prof.iat.DispatchMessageW == builtin.iat.DispatchMessageW &&
              prof.iat.DoDragDrop == builtin.iat.DoDragDrop, "5.1.5 IAT matches builtin");
        Check(prof.vram.PinForRead == builtin.vram.PinForRead &&
              prof.vram.ReaderDestroy == builtin.vram.ReaderDestroy, "5.1.5 VRAM matches builtin");
        Check(prof.tip.Draw == builtin.tip.Draw &&
              prof.tip.BlitCallerReturn == builtin.tip.BlitCallerReturn, "5.1.5 Tip matches builtin");
        Check(prof.paint.Root == builtin.paint.Root &&
              prof.paint.MouseDefaultEventCaller == builtin.paint.MouseDefaultEventCaller, "5.1.5 Paint matches builtin");
        Check(prof.stroke.Consume == builtin.stroke.Consume &&
              prof.stroke.Destructor == builtin.stroke.Destructor, "5.1.5 Stroke matches builtin");
        Check(prof.document.SharedCopy == builtin.document.SharedCopy &&
              prof.document.RegistryCb1 == builtin.document.RegistryCb1, "5.1.5 Document matches builtin");
        Check(prof.queue.EnqueueReturns == builtin.queue.EnqueueReturns, "5.1.5 Queue.EnqueueReturns[8] exact match");
        Check(prof.paint.InvalidateCallers == builtin.paint.InvalidateCallers, "5.1.5 Paint.InvalidateCallers[2] exact match");
        Check(prof.stylus.WintabOnMessage == builtin.stylus.WintabOnMessage, "5.1.5 Stylus matches builtin");
        Check(prof.cancel.Process == builtin.cancel.Process, "5.1.5 Cancel matches builtin");
        Check(prof.tool.AppHostGlobal == builtin.tool.AppHostGlobal, "5.1.5 Tool matches builtin");
        // Verify ALL 185 builtin RVAs match 1-to-1
        bool allBuiltinMatch = true;
        for (const auto& kv : builtin.allRvas) {
            if (prof.LookupRva(kv.first.c_str()) != kv.second) {
                std::fprintf(stderr, "  5.1.5 mismatch on %s: json=0x%x builtin=0x%x\n",
                    kv.first.c_str(), prof.LookupRva(kv.first.c_str()), kv.second);
                allBuiltinMatch = false;
            }
        }
        Check(allBuiltinMatch, "5.1.5 ALL builtin RVA entries match JSON 1-to-1");
    }

    // Reject verified == false even on genuine PE!
    {
        const std::string unver = ReplaceAll(jsonText, "\"verified\": true", "\"verified\": false");
        BrushLabProfileV2::BrushLabRuntimeProfile tmp;
        CspProfileV2::ModuleStatus tmpSt = CspProfileV2::ModuleStatus::Uninitialized;
        Check(!BrushLabProfileV2::LoadAndVerifyFromJson(
            unver.data(), unver.size(), computedSha, pe.Base(), reader, tmp, tmpSt, pe.peImageBase, &err) &&
            tmpSt == CspProfileV2::ModuleStatus::GuardMismatch,
            "verified:false rejected on real PE");
    }

    // Exhaustive single-byte tamper test across ALL 68 guards!
    int tamperRejected = 0;
    for (const auto& g : prof.guards) {
        // Choose a non-wildcard byte (and for CallSite/DataRef/OffsetInsn ALSO test flipping a disp byte!)
        size_t flipOff = 0;
        if (g.spec.kind == CspProfileV2::GuardKind::CallSite ||
            g.spec.kind == CspProfileV2::GuardKind::DataRef ||
            g.spec.kind == CspProfileV2::GuardKind::OffsetInsn) {
            flipOff = g.spec.dispOffset; // tests displacement/target verification specifically!
        } else {
            flipOff = 0; // byte 0 (even for chained guards, byte[0]^1 != 0xE9 unless original==0xE8)
            if (g.chained && (pe.image[g.spec.rva] ^ 1u) == 0xE9u) flipOff = 6;
        }
        pe.image[g.spec.rva + flipOff] ^= 0x01u;
        std::string failSym;
        const bool passedTampered = BrushLabProfileV2::VerifyAllGuards(pe.Base(), prof, reader, &failSym);
        pe.image[g.spec.rva + flipOff] ^= 0x01u;
        if (!passedTampered) ++tamperRejected;
        else {
            std::fprintf(stderr, "  [TAMPER LEAK] %s guard %s at rva=0x%x+%zu was NOT rejected!\n",
                label, g.symbol.c_str(), g.spec.rva, flipOff);
        }
    }
    Check(tamperRejected == static_cast<int>(prof.guards.size()), "100% of all 68 guards reject single-byte tamper");

    // Verify chained 0xE9 detour simulation on Route.HookAxis & Route.HookQuad
    for (const char* sym : {"Route.HookAxis", "Route.HookQuad"}) {
        const auto* cg = prof.FindGuard(sym);
        Check(cg != nullptr && cg->chained, "chained guard present");
        if (cg) {
            uint8_t saved[5]{};
            std::memcpy(saved, pe.image.data() + cg->spec.rva, 5);
            pe.image[cg->spec.rva + 0] = 0xE9;
            pe.image[cg->spec.rva + 1] = 0xAA;
            pe.image[cg->spec.rva + 2] = 0xBB;
            pe.image[cg->spec.rva + 3] = 0xCC;
            pe.image[cg->spec.rva + 4] = 0x01;
            Check(BrushLabProfileV2::VerifyAllGuards(pe.Base(), prof, reader), "chained 0xE9 detour accepted on real PE");
            pe.image[cg->spec.rva + 7] ^= 0x01u;
            Check(!BrushLabProfileV2::VerifyAllGuards(pe.Base(), prof, reader), "chained tail tamper rejected on real PE");
            pe.image[cg->spec.rva + 7] ^= 0x01u;
            std::memcpy(pe.image.data() + cg->spec.rva, saved, 5);
        }
    }

    // Verify structural vtable tamper rejection (Tip.DcVtable + 0x260)
    pe.image[prof.tip.DcVtable + 0x260u] ^= 0x01u;
    {
        BrushLabProfileV2::BrushLabRuntimeProfile tmp;
        CspProfileV2::ModuleStatus tmpSt = CspProfileV2::ModuleStatus::Uninitialized;
        Check(!BrushLabProfileV2::LoadAndVerifyFromJson(
            jsonText.data(), jsonText.size(), computedSha, pe.Base(), reader, tmp, tmpSt, pe.peImageBase, &err) &&
            tmpSt == CspProfileV2::ModuleStatus::VtableMismatch,
            "vtable slot tamper rejected with VtableMismatch");
    }
    pe.image[prof.tip.DcVtable + 0x260u] ^= 0x01u;

    // Cross-version spoofed-hash rejection test
    if (otherVersionJson && !otherVersionJson->empty()) {
        // Spoof the other version's host.sha256 to match this PE's hash -> guards MUST reject!
        std::string spoofed = *otherVersionJson;
        const size_t pos = spoofed.find("\"sha256\": \"");
        if (pos != std::string::npos && pos + 11 + 64 <= spoofed.size()) {
            spoofed.replace(pos + 11, 64, computedSha);
        }
        BrushLabProfileV2::BrushLabRuntimeProfile tmp;
        CspProfileV2::ModuleStatus tmpSt = CspProfileV2::ModuleStatus::Uninitialized;
        Check(!BrushLabProfileV2::LoadAndVerifyFromJson(
            spoofed.data(), spoofed.size(), computedSha, pe.Base(), reader, tmp, tmpSt, pe.peImageBase, &err) &&
            tmpSt == CspProfileV2::ModuleStatus::GuardMismatch,
            "cross-version spoofed-hash JSON rejected by live guards");
    }

    // Re-verify clean restored PE still passes 100%
    Check(BrushLabProfileV2::VerifyAllGuards(pe.Base(), prof, reader), "clean restored PE re-verifies 100%");
    std::printf("[REPLAY] %s OK (guards=%zu, rvas=%zu, tamper_rejected=%d/%zu)\n",
        label, prof.guards.size(), prof.allRvas.size(), tamperRejected, prof.guards.size());
}

} // namespace

int main() {
    auto getEnvW = [](const wchar_t* name) -> std::wstring {
        wchar_t buf[32768]{};
        const DWORD n = GetEnvironmentVariableW(name, buf, static_cast<DWORD>(_countof(buf)));
        return (n > 0 && n < _countof(buf)) ? std::wstring(buf, n) : std::wstring();
    };
    auto getEnvA = [](const char* name) -> std::string {
        char buf[32768]{};
        const DWORD n = GetEnvironmentVariableA(name, buf, static_cast<DWORD>(_countof(buf)));
        return (n > 0 && n < _countof(buf)) ? std::string(buf, n) : std::string();
    };

    const std::wstring exeA = getEnvW(L"CSPPLUS_REPLAY_EXE_A");
    const std::wstring exeB = getEnvW(L"CSPPLUS_REPLAY_EXE_B");
    const std::string profA = getEnvA("CSPPLUS_REPLAY_PROFILE_A");
    const std::string profB = getEnvA("CSPPLUS_REPLAY_PROFILE_B");
    static constexpr char kShaA[] =
        "6a80a8ff77f1b58cfbab73af6b7b3319706e0a6cbbbc44e87f09845ff5a31946";
    static constexpr char kShaB[] =
        "4363ae9de259378fd1618da93ac90a7da4fcdbf6867b2dc52ded73c321ca33c0";

    TestBuiltin515ProfileComplete();
    TestSyntheticGuardKinds();
    TestDynamicVpAbsentAndUnknownHostRefusal();

    if (!exeA.empty() && !exeB.empty() && !profA.empty() && !profB.empty()) {
        const std::string jsonA = ReadWholeFile(profA.c_str());
        const std::string jsonB = ReadWholeFile(profB.c_str());
        TestJsonSelectionAndValidation(jsonB, kShaB);
        RunRealPeReplayTest("HostProfileA", exeA.c_str(), profA.c_str(), kShaA, true, &jsonB);
        RunRealPeReplayTest("HostProfileB", exeB.c_str(), profB.c_str(), kShaB, false, &jsonA);
    } else {
        std::printf("[REPLAY] Skipped optional local-PE replay (set CSPPLUS_REPLAY_EXE_A/B and CSPPLUS_REPLAY_PROFILE_A/B to enable).\n");
    }

    std::printf("\n=== SUMMARY: passed=%d failed=%d ===\n", gPassed, gFailed);
    return gFailed == 0 ? 0 : 1;
}
