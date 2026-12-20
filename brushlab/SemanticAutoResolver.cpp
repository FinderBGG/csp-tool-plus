#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "SemanticAutoResolver.h"

#include <windows.h>
#include "hde64.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <sstream>
#include <vector>

namespace BrushLabSemanticL2 {
namespace {

bool SafeCopy(void* dst, const void* src, size_t n) noexcept {
    if (!dst || !src || n == 0) return false;
    __try {
        std::memcpy(dst, src, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

struct PeImage {
    const uint8_t* base = nullptr;
    size_t maxBytes = 0;
    bool isMapped = true;
    uint64_t imageBaseHdr = 0;
    uint32_t sizeOfImage = 0;
    uint32_t timeDateStamp = 0;
    uint32_t textBegin = 0, textEnd = 0;
    uint32_t rdataBegin = 0, rdataEnd = 0;
    uint32_t dataBegin = 0, dataEnd = 0;
    uint32_t pdataBegin = 0, pdataEnd = 0;
    uint32_t importDirRva = 0, importDirSize = 0;

    struct Sec { uint32_t vrva, vsz, roff, rsz; };
    std::vector<Sec> secs;

    const uint8_t* PtrAtRva(uint32_t rva, size_t len = 1) const noexcept {
        if (!base || len == 0) return nullptr;
        if (isMapped) {
            if (uint64_t(rva) + uint64_t(len) > uint64_t(sizeOfImage)) return nullptr;
            return base + rva;
        }
        for (const auto& s : secs) {
            if (rva >= s.vrva && uint64_t(rva - s.vrva) + uint64_t(len) <= uint64_t(s.rsz)) {
                const uint64_t off = uint64_t(s.roff) + uint64_t(rva - s.vrva);
                if (off + len <= maxBytes) return base + off;
            }
        }
        return nullptr;
    }

    uint64_t PointerBase() const noexcept {
        return isMapped ? reinterpret_cast<uint64_t>(base) : imageBaseHdr;
    }
};

bool ParsePeImage(const uint8_t* base, size_t maxBytes, bool isMapped, PeImage& out) noexcept {
    out = {};
    if (!base || (!isMapped && maxBytes < 0x400)) return false;
    out.base = base;
    out.maxBytes = maxBytes;
    out.isMapped = isMapped;

    IMAGE_DOS_HEADER dos{};
    if (!SafeCopy(&dos, base, sizeof(dos)) || dos.e_magic != IMAGE_DOS_SIGNATURE) return false;
    if (dos.e_lfanew < 0x40 || dos.e_lfanew > 0x4000) return false;
    if (!isMapped && size_t(dos.e_lfanew) + sizeof(IMAGE_NT_HEADERS64) > maxBytes) return false;

    IMAGE_NT_HEADERS64 nt{};
    if (!SafeCopy(&nt, base + dos.e_lfanew, sizeof(nt)) ||
        nt.Signature != IMAGE_NT_SIGNATURE ||
        nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        return false;
    }
    out.imageBaseHdr = nt.OptionalHeader.ImageBase;
    out.sizeOfImage = nt.OptionalHeader.SizeOfImage;
    out.timeDateStamp = nt.FileHeader.TimeDateStamp;
    if (out.sizeOfImage < 0x1000) return false;

    const auto& exc = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    out.pdataBegin = exc.VirtualAddress;
    out.pdataEnd = exc.VirtualAddress + exc.Size;
    const auto& imp = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    out.importDirRva = imp.VirtualAddress;
    out.importDirSize = imp.Size;

    const size_t secOff = size_t(dos.e_lfanew) + sizeof(DWORD) + sizeof(IMAGE_FILE_HEADER) +
                          nt.FileHeader.SizeOfOptionalHeader;
    const uint16_t numSec = nt.FileHeader.NumberOfSections;
    if (numSec == 0 || numSec > 64) return false;
    if (!isMapped && secOff + size_t(numSec) * sizeof(IMAGE_SECTION_HEADER) > maxBytes) return false;

    out.secs.reserve(numSec);
    struct UnnamedSec { uint32_t va, span; };
    std::vector<UnnamedSec> fallbackSecs;
    for (uint16_t i = 0; i < numSec; ++i) {
        IMAGE_SECTION_HEADER sh{};
        if (!SafeCopy(&sh, base + secOff + size_t(i) * sizeof(sh), sizeof(sh))) return false;
        out.secs.push_back({sh.VirtualAddress, sh.Misc.VirtualSize, sh.PointerToRawData, sh.SizeOfRawData});
        const uint32_t span = isMapped
            ? (std::max)(sh.Misc.VirtualSize, sh.SizeOfRawData)
            : (std::min)(sh.Misc.VirtualSize ? sh.Misc.VirtualSize : sh.SizeOfRawData, sh.SizeOfRawData);
        const bool isRsrcOrReloc =
            (std::memcmp(sh.Name, ".rsrc", 5) == 0 && sh.Name[5] == 0) ||
            (std::memcmp(sh.Name, ".reloc", 6) == 0 && sh.Name[6] == 0);
        if (!isRsrcOrReloc && sh.VirtualAddress >= 0x1000u && span >= 0x1000u &&
            uint64_t(sh.VirtualAddress) + span <= out.sizeOfImage) {
            fallbackSecs.push_back({sh.VirtualAddress, span});
        }
        if (std::memcmp(sh.Name, ".text", 5) == 0 && sh.Name[5] == 0) {
            out.textBegin = sh.VirtualAddress;
            out.textEnd = sh.VirtualAddress + span;
        } else if (std::memcmp(sh.Name, ".rdata", 6) == 0 && sh.Name[6] == 0) {
            out.rdataBegin = sh.VirtualAddress;
            out.rdataEnd = sh.VirtualAddress + span;
        } else if (std::memcmp(sh.Name, ".data", 5) == 0 && sh.Name[5] == 0) {
            out.dataBegin = sh.VirtualAddress;
            out.dataEnd = sh.VirtualAddress + span;
        }
    }
    // Packed MSVC x64 host fallback (e.g., CSP 5.1.0 where section names are blanked to '\0').
    if ((out.textEnd <= out.textBegin || out.rdataEnd <= out.rdataBegin) && fallbackSecs.size() >= 2u) {
        if (out.textEnd <= out.textBegin) {
            size_t textIdx = 0;
            for (size_t i = 0; i < fallbackSecs.size(); ++i) {
                if (fallbackSecs[i].va == nt.OptionalHeader.BaseOfCode) { textIdx = i; break; }
            }
            out.textBegin = fallbackSecs[textIdx].va;
            out.textEnd = fallbackSecs[textIdx].va + fallbackSecs[textIdx].span;
        }
        if (out.rdataEnd <= out.rdataBegin) {
            for (const auto& s : fallbackSecs) {
                if (s.va >= out.textEnd) {
                    out.rdataBegin = s.va;
                    out.rdataEnd = s.va + s.span;
                    break;
                }
            }
        }
        if (out.dataEnd <= out.dataBegin) {
            for (const auto& s : fallbackSecs) {
                if (s.va >= out.rdataEnd) {
                    out.dataBegin = s.va;
                    out.dataEnd = s.va + s.span;
                    break;
                }
            }
        }
    }
    return out.textEnd > out.textBegin && out.rdataEnd > out.rdataBegin;
}

std::string BytesToHex(const uint8_t* p, size_t n) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string s;
    s.reserve(n * 2);
    for (size_t i = 0; i < n; ++i) {
        s.push_back(kHex[p[i] >> 4]);
        s.push_back(kHex[p[i] & 0x0Fu]);
    }
    return s;
}

bool HexToBytes(const std::string& hex, std::vector<uint8_t>& out) noexcept {
    if (hex.empty() || (hex.size() & 1u) != 0u) return false;
    out.resize(hex.size() / 2);
    auto nib = [](char c, uint8_t& v) noexcept -> bool {
        if (c >= '0' && c <= '9') { v = uint8_t(c - '0'); return true; }
        if (c >= 'a' && c <= 'f') { v = uint8_t(10 + c - 'a'); return true; }
        if (c >= 'A' && c <= 'F') { v = uint8_t(10 + c - 'A'); return true; }
        return false;
    };
    for (size_t i = 0; i < out.size(); ++i) {
        uint8_t hi = 0, lo = 0;
        if (!nib(hex[i * 2], hi) || !nib(hex[i * 2 + 1], lo)) return false;
        out[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return true;
}

bool StrIEq(const char* a, const char* b) noexcept {
    if (!a || !b) return false;
    while (*a && *b) {
        const int ca = std::tolower(static_cast<unsigned char>(*a++));
        const int cb = std::tolower(static_cast<unsigned char>(*b++));
        if (ca != cb) return false;
    }
    return *a == 0 && *b == 0;
}

// ============================================================================
// Module 0: PE Import Directory IAT Resolver (all 27 BrushLab IAT slots)
// ============================================================================
struct IatTargetSpec {
    const char* key;
    const char* dll;
    const char* fn;
};

static constexpr IatTargetSpec kIatSpecs[27] = {
    {"Iat.DispatchMessageW",        "USER32.dll",   "DispatchMessageW"},
    {"Iat.BeginPaint",              "USER32.dll",   "BeginPaint"},
    {"Iat.EndPaint",                "USER32.dll",   "EndPaint"},
    {"Iat.GetPropW",                "USER32.dll",   "GetPropW"},
    {"Iat.InvalidateRect",          "USER32.dll",   "InvalidateRect"},
    {"Iat.UpdateWindow",            "USER32.dll",   "UpdateWindow"},
    {"Iat.SetCursor",               "USER32.dll",   "SetCursor"},
    {"Iat.GetUpdateRect",           "USER32.dll",   "GetUpdateRect"},
    {"Iat.GetUpdateRgn",            "USER32.dll",   "GetUpdateRgn"},
    {"Iat.DefWindowProcW",          "USER32.dll",   "DefWindowProcW"},
    {"Iat.SendMessageTimeoutW",     "USER32.dll",   "SendMessageTimeoutW"},
    {"Iat.GetMessageW",             "USER32.dll",   "GetMessageW"},
    {"Iat.SendNotifyMessageW",      "USER32.dll",   "SendNotifyMessageW"},
    {"Iat.SendMessageW",            "USER32.dll",   "SendMessageW"},
    {"Iat.PeekMessageW",            "USER32.dll",   "PeekMessageW"},
    {"Iat.CallWindowProcW",         "USER32.dll",   "CallWindowProcW"},
    {"Iat.DestroyWindow",           "USER32.dll",   "DestroyWindow"},
    {"Iat.ShowWindow",              "USER32.dll",   "ShowWindow"},
    {"Iat.MoveWindow",              "USER32.dll",   "MoveWindow"},
    {"Iat.SetWindowPos",            "USER32.dll",   "SetWindowPos"},
    {"Iat.SetParent",               "USER32.dll",   "SetParent"},
    {"Iat.WaitForSingleObject",     "KERNEL32.dll", "WaitForSingleObject"},
    {"Iat.WaitForSingleObjectEx",   "KERNEL32.dll", "WaitForSingleObjectEx"},
    {"Iat.Sleep",                   "KERNEL32.dll", "Sleep"},
    {"Iat.MsgWaitForMultipleObjects","USER32.dll",  "MsgWaitForMultipleObjects"},
    {"Iat.MessageBoxW",             "USER32.dll",   "MessageBoxW"},
    {"Iat.DoDragDrop",              "ole32.dll",    "DoDragDrop"},
};

uint32_t ResolveIatSlots(const PeImage& pe, L2AutoProfile& out) noexcept {
    if (!pe.importDirRva || pe.importDirSize < sizeof(IMAGE_IMPORT_DESCRIPTOR)) return 0;
    uint32_t resolved = 0;
    const uint32_t maxDescs = pe.importDirSize / sizeof(IMAGE_IMPORT_DESCRIPTOR);
    for (uint32_t di = 0; di < maxDescs && di < 512u; ++di) {
        IMAGE_IMPORT_DESCRIPTOR desc{};
        const uint8_t* dp = pe.PtrAtRva(pe.importDirRva + di * sizeof(desc), sizeof(desc));
        if (!dp || !SafeCopy(&desc, dp, sizeof(desc))) break;
        if (desc.Name == 0 && desc.FirstThunk == 0) break;

        char dllName[128]{};
        const uint8_t* np = pe.PtrAtRva(desc.Name, 1);
        if (!np) continue;
        for (size_t k = 0; k + 1 < sizeof(dllName); ++k) {
            const uint8_t* ch = pe.PtrAtRva(desc.Name + uint32_t(k), 1);
            if (!ch) break;
            uint8_t b = 0;
            if (!SafeCopy(&b, ch, 1) || b == 0) break;
            dllName[k] = static_cast<char>(b);
        }

        // Check if this DLL is one we care about
        bool wantedDll = false;
        for (const auto& sp : kIatSpecs) {
            if (StrIEq(dllName, sp.dll)) { wantedDll = true; break; }
        }
        if (!wantedDll) continue;

        const uint32_t intRva = desc.OriginalFirstThunk ? desc.OriginalFirstThunk : desc.FirstThunk;
        const uint32_t iatRva = desc.FirstThunk;
        if (!intRva || !iatRva) continue;

        for (uint32_t ti = 0; ti < 4096u; ++ti) {
            uint64_t thunk = 0;
            const uint8_t* tp = pe.PtrAtRva(intRva + ti * 8u, 8u);
            if (!tp || !SafeCopy(&thunk, tp, 8u) || thunk == 0) break;
            if ((thunk & IMAGE_ORDINAL_FLAG64) != 0) continue;
            const uint32_t nameRva = static_cast<uint32_t>(thunk) + 2u; // skip Hint WORD
            char fnName[128]{};
            for (size_t k = 0; k + 1 < sizeof(fnName); ++k) {
                const uint8_t* ch = pe.PtrAtRva(nameRva + uint32_t(k), 1);
                if (!ch) break;
                uint8_t b = 0;
                if (!SafeCopy(&b, ch, 1) || b == 0) break;
                fnName[k] = static_cast<char>(b);
            }
            for (const auto& sp : kIatSpecs) {
                if (StrIEq(dllName, sp.dll) && std::strcmp(fnName, sp.fn) == 0) {
                    const uint32_t slotRva = iatRva + ti * 8u;
                    if (out.rvas.find(sp.key) == out.rvas.end()) {
                        out.rvas[sp.key] = slotRva;
                        ++resolved;
                    }
                    break;
                }
            }
        }
    }
    return resolved;
}

// ============================================================================
// Module 1: Strict 1-of-1 MSVC x64 RTTI -> COL -> Vtable Graph Resolver
// ============================================================================
struct RttiTriple {
    uint32_t tdRva = 0;
    uint32_t colRva = 0;
    uint32_t vtableRva = 0;
};

bool FindUniqueRttiTriple(const PeImage& pe, const char* rttiName, RttiTriple& out) noexcept {
    out = {};
    if (!rttiName || !*rttiName) return false;
    const size_t nameLen = std::strlen(rttiName) + 1u; // include NUL

    auto findUniqueTd = [&](uint32_t secBegin, uint32_t secEnd, uint32_t& outTd) -> uint32_t {
        if (secEnd <= secBegin) return 0u;
        const size_t len = secEnd - secBegin;
        const uint8_t* ptr = pe.PtrAtRva(secBegin, len);
        if (!ptr) return 0u;
        uint32_t hits = 0;
        for (size_t i = 0x10; i + nameLen <= len; ++i) {
            if (ptr[i] == static_cast<uint8_t>(rttiName[0]) &&
                std::memcmp(ptr + i, rttiName, nameLen) == 0) {
                outTd = secBegin + static_cast<uint32_t>(i) - 0x10u;
                ++hits;
                if (hits > 1u) return hits;
            }
        }
        return hits;
    };

    uint32_t tdRva = 0;
    uint32_t tdHits = findUniqueTd(pe.dataBegin, pe.dataEnd, tdRva);
    if (tdHits == 0u) tdHits = findUniqueTd(pe.rdataBegin, pe.rdataEnd, tdRva);
    if (tdHits != 1u || tdRva == 0u) return false;

    const size_t rdataLen = pe.rdataEnd - pe.rdataBegin;
    const uint8_t* rdataPtr = pe.PtrAtRva(pe.rdataBegin, rdataLen);
    if (!rdataPtr) return false;

    // Locate primary CompleteObjectLocator (sig=1, offset=0, cdOffset=0, pTD=tdRva, pSelf=colRva)
    uint32_t colRva = 0;
    uint32_t colHits = 0;
    for (size_t i = 0; i + 24u <= rdataLen; i += 4u) {
        uint32_t d[6]{};
        std::memcpy(d, rdataPtr + i, sizeof(d));
        const uint32_t curRva = pe.rdataBegin + static_cast<uint32_t>(i);
        if (d[0] == 1u && d[1] == 0u && d[2] == 0u && d[3] == tdRva && d[5] == curRva) {
            colRva = curRva;
            ++colHits;
            if (colHits > 1u) return false;
        }
    }
    if (colHits != 1u || colRva == 0u) return false;

    const uint64_t expectedColVa = pe.PointerBase() + colRva;
    uint32_t vtRva = 0;
    uint32_t vtHits = 0;
    for (size_t i = 0; i + 16u <= rdataLen; i += 8u) {
        uint64_t v = 0;
        std::memcpy(&v, rdataPtr + i, 8);
        if (v == expectedColVa) {
            vtRva = pe.rdataBegin + static_cast<uint32_t>(i) + 8u;
            ++vtHits;
            if (vtHits > 1u) return false;
        }
    }
    if (vtHits != 1u || vtRva == 0u) return false;

    out.tdRva = tdRva;
    out.colRva = colRva;
    out.vtableRva = vtRva;
    return true;
}

// ============================================================================
// hde64 Semantic Instruction Helpers (True Instruction-Boundary Decoding!)
// ============================================================================
bool ValidatePrologueHde64(const PeImage& pe, uint32_t rva, std::string& outPrologueHex, uint32_t& decodedCount) noexcept {
    if (rva < pe.textBegin || rva + 16u > pe.textEnd) return false;
    uint8_t buf[32]{};
    const uint8_t* p = pe.PtrAtRva(rva, sizeof(buf));
    if (!p || !SafeCopy(buf, p, sizeof(buf))) return false;

    // Decode first 3 instructions cleanly via hde64_disasm; reject F_ERROR / INT3 / HLT
    size_t off = 0;
    int good = 0;
    for (; good < 3 && off < 24u; ++good) {
        hde64s hs{};
        const unsigned int len = hde64_disasm(buf + off, &hs);
        if (len == 0 || (hs.flags & F_ERROR) != 0 || hs.opcode == 0xccu || hs.opcode == 0xf4u) {
            return false;
        }
        off += len;
        ++decodedCount;
    }
    if (good < 2) return false;
    outPrologueHex = BytesToHex(buf, 8u);
    return true;
}

// Decode a 1-instruction accessor getter using hde64: mov rax/eax, [rcx + disp] ; ret
bool DecodeGetterDispHde64(const PeImage& pe, uint32_t rva, uint32_t& outDisp, bool& outIs64, uint32_t& decodedCount) noexcept {
    if (rva < pe.textBegin || rva + 12u > pe.textEnd) return false;
    uint8_t buf[16]{};
    const uint8_t* p = pe.PtrAtRva(rva, sizeof(buf));
    if (!p || !SafeCopy(buf, p, sizeof(buf))) return false;

    hde64s hs1{};
    const unsigned int l1 = hde64_disasm(buf, &hs1);
    if (l1 == 0 || (hs1.flags & F_ERROR) != 0 || l1 > 10u) return false;
    ++decodedCount;
    if (hs1.opcode != 0x8bu || (hs1.flags & F_MODRM) == 0) return false;
    // Dest must be RAX/EAX (reg==0), base must be RCX (rm==1, rex_b==0, no SIB)
    if (hs1.modrm_reg != 0 || hs1.modrm_rm != 1 || hs1.rex_b != 0 || (hs1.flags & F_SIB) != 0) return false;
    if (hs1.modrm_mod == 1 && (hs1.flags & F_DISP8) != 0) {
        outDisp = hs1.disp.disp8;
    } else if (hs1.modrm_mod == 2 && (hs1.flags & F_DISP32) != 0) {
        outDisp = hs1.disp.disp32;
    } else {
        return false;
    }
    outIs64 = (hs1.rex_w != 0);

    hde64s hs2{};
    const unsigned int l2 = hde64_disasm(buf + l1, &hs2);
    if (l2 == 0 || (hs2.flags & F_ERROR) != 0) return false;
    ++decodedCount;
    return hs2.opcode == 0xc3u; // ret
}

// Walk true instruction boundaries inside [beginRva, endRva) via hde64_disasm and collect all
// direct CALL rel32 targets + check for specific immediate / SSE2 opcode patterns!
struct DecodedFuncSummary {
    std::vector<uint32_t> calls;
    bool hasRoundMaskImm = false; // imm32 == 0xffffff01
    bool hasPmulld = false;       // 66 0F 38 40 (pmulld)
    bool hasFillFF = false;       // imm8/imm32 == 0xff (memset 0xFF)
    bool hasClamp7fff0000 = false; // imm32 == 0x7fff0000
    bool hasError = false;
};

DecodedFuncSummary AnalyzeFuncHde64(const PeImage& pe, uint32_t b, uint32_t e, uint32_t& decodedCount) noexcept {
    DecodedFuncSummary sum{};
    if (e <= b || b < pe.textBegin || e > pe.textEnd) { sum.hasError = true; return sum; }
    const size_t sz = e - b;
    const uint8_t* code = pe.PtrAtRva(b, sz);
    if (!code) { sum.hasError = true; return sum; }

    size_t off = 0;
    while (off < sz) {
        // Detect pmulld (66 [4x] 0F 38 40) cleanly before hde64 skips past 0F 38
        if (off + 4u <= sz && code[off] == 0x66u) {
            size_t k = off + 1u;
            if (k < sz && (code[k] & 0xF0u) == 0x40u) ++k;
            if (k + 3u <= sz && code[k] == 0x0Fu && code[k + 1u] == 0x38u && code[k + 2u] == 0x40u) {
                sum.hasPmulld = true;
            }
        }
        hde64s hs{};
        const unsigned int len = hde64_disasm(code + off, &hs);
        if (len == 0 || off + len > sz) {
            ++off;
            continue;
        }
        ++decodedCount;
        if (hs.opcode == 0xe8u && (hs.flags & F_IMM32) != 0) {
            const int32_t rel = static_cast<int32_t>(hs.imm.imm32);
            const int64_t tgt = int64_t(b) + int64_t(off) + int64_t(len) + int64_t(rel);
            if (tgt >= int64_t(pe.textBegin) && tgt < int64_t(pe.textEnd)) {
                sum.calls.push_back(static_cast<uint32_t>(tgt));
            }
        }
        if ((hs.flags & F_IMM32) != 0) {
            if (hs.imm.imm32 == 0xffffff01u) sum.hasRoundMaskImm = true;
            if (hs.imm.imm32 == 0x7fff0000u) sum.hasClamp7fff0000 = true;
            if (hs.imm.imm32 == 0x000000ffu) sum.hasFillFF = true;
        }
        if ((hs.flags & F_IMM8) != 0 && hs.imm.imm8 == 0xffu) {
            sum.hasFillFF = true;
        }
        off += len;
    }
    return sum;
}

// ============================================================================
// Module 2 & 3: PWLiquify & PWVOffscreenAccessor hde64 Semantic Resolution
// ============================================================================
bool ResolveLiquifyAndAccessorHde64(
    const PeImage& pe, uint32_t liqVtableRva, uint32_t accVtableRva, L2AutoProfile& out) noexcept
{
    if (!liqVtableRva || pe.pdataEnd <= pe.pdataBegin) return false;

    uint64_t v4Va = 0;
    const uint8_t* v4p = pe.PtrAtRva(liqVtableRva + 4u * 8u, 8);
    if (!v4p || !SafeCopy(&v4Va, v4p, 8)) return false;
    const uint64_t pb = pe.PointerBase();
    if (v4Va <= pb + pe.textBegin || v4Va >= pb + pe.textEnd) return false;
    const uint32_t v4Rva = static_cast<uint32_t>(v4Va - pb);

    const size_t pdataBytes = pe.pdataEnd - pe.pdataBegin;
    const uint8_t* pdataPtr = pe.PtrAtRva(pe.pdataBegin, pdataBytes);
    if (!pdataPtr) return false;
    const size_t nFuncs = pdataBytes / 12u;

    struct FuncRange { uint32_t b, e; };
    std::vector<FuncRange> nearFuncs;
    const uint32_t winLo = (v4Rva > 0x9000u) ? (v4Rva - 0x9000u) : pe.textBegin;
    for (size_t i = 0; i < nFuncs; ++i) {
        uint32_t rf[3]{};
        std::memcpy(rf, pdataPtr + i * 12u, 12u);
        if (rf[0] >= winLo && rf[0] < v4Rva && rf[1] > rf[0]) {
            nearFuncs.push_back({rf[0], rf[1]});
        }
    }

    // 1. LiqWarpNearest (480..900B + imm 0xffffff01 + 7 exact hde64-decoded PWVOffscreenAccessor getters)
    uint32_t nearestRva = 0, setPosRva = 0, fillAlphaRva = 0;
    uint32_t nearestHits = 0;
    size_t nearestIdx = 0;
    for (size_t i = 0; i < nearFuncs.size(); ++i) {
        const auto& f = nearFuncs[i];
        const uint32_t sz = f.e - f.b;
        if (sz < 480u || sz > 900u) continue;
        const auto sum = AnalyzeFuncHde64(pe, f.b, f.e, out.hdeDecodedInsns);
        if (!sum.hasRoundMaskImm || sum.calls.size() < 11u) continue;

        bool gA = false, gC = false, gAStr = false, gCStr = false, gAStep = false, gCStep = false, gImg = false;
        uint32_t candFill = 0, candSetPos = 0;
        for (size_t ci = 0; ci < sum.calls.size(); ++ci) {
            uint32_t disp = 0;
            bool is64 = false;
            if (DecodeGetterDispHde64(pe, sum.calls[ci], disp, is64, out.hdeDecodedInsns)) {
                if (is64 && disp == 0x58u) gA = true;
                else if (is64 && disp == 0x60u) gC = true;
                else if (!is64 && disp == 0xa0u) gAStr = true;
                else if (!is64 && disp == 0x98u) gCStr = true;
                else if (!is64 && disp == 0x9cu) gAStep = true;
                else if (!is64 && disp == 0x94u) gCStep = true;
                else if (is64 && disp == 0x08u) {
                    gImg = true;
                    if (ci + 1u < sum.calls.size()) candFill = sum.calls[ci + 1u];
                }
            } else if (gImg && !candSetPos && ci > 8u) {
                // Verify SetPos prologue via hde64 (sub rsp, 0x38)
                const uint8_t* sp = pe.PtrAtRva(sum.calls[ci], 8);
                uint8_t sb[8]{};
                if (sp && SafeCopy(sb, sp, 8) && sb[0] == 0x48u && sb[1] == 0x83u && sb[2] == 0xecu && sb[3] == 0x38u) {
                    candSetPos = sum.calls[ci];
                }
            }
        }
        if (gA && gC && gAStr && gCStr && gAStep && gCStep && gImg && candFill && candSetPos) {
            nearestRva = f.b;
            setPosRva = candSetPos;
            fillAlphaRva = candFill;
            nearestIdx = i;
            ++nearestHits;
        }
    }
    if (nearestHits != 1u) return false;

    // 2. LiqWarpBilinear (contiguous chunk right before LiqWarpNearest with pmulld + >=4 SetPos calls)
    uint32_t bilinearRva = 0;
    uint32_t bilinearHits = 0;
    for (size_t i = 0; i < nearestIdx; ++i) {
        const auto& f = nearFuncs[i];
        const uint32_t sz = f.e - f.b;
        if (sz < 1200u || sz > 3200u) continue;
        const auto sum = AnalyzeFuncHde64(pe, f.b, f.e, out.hdeDecodedInsns);
        if (!sum.hasPmulld) continue;
        uint32_t spCalls = 0;
        for (uint32_t c : sum.calls) {
            if (c == setPosRva) ++spCalls;
        }
        if (spCalls < 4u) continue;
        uint32_t entry = f.b;
        if (i > 0 && nearFuncs[i - 1u].e == f.b && (nearFuncs[i - 1u].e - nearFuncs[i - 1u].b) <= 512u) {
            entry = nearFuncs[i - 1u].b;
        }
        bilinearRva = entry;
        ++bilinearHits;
    }
    if (bilinearHits != 1u) return false;

    // 3. LiqApplyNearest (right before vtable[4] with imm 0x7fff0000 + >=3 SetPos calls)
    uint32_t applyRva = 0;
    uint32_t applyHits = 0;
    for (size_t i = nearFuncs.size(); i-- > 0;) {
        const auto& f = nearFuncs[i];
        if (v4Rva - f.b > 0x900u) break;
        const auto sum = AnalyzeFuncHde64(pe, f.b, f.e, out.hdeDecodedInsns);
        if (!sum.hasClamp7fff0000) continue;
        uint32_t spCalls = 0;
        for (uint32_t c : sum.calls) {
            if (c == setPosRva) ++spCalls;
        }
        if (spCalls < 2u) continue;
        uint32_t entry = f.b;
        size_t k = i;
        while (k > 0 && nearFuncs[k - 1u].e == entry && (nearFuncs[k - 1u].e - nearFuncs[k - 1u].b) <= 512u) {
            entry = nearFuncs[k - 1u].b;
            --k;
        }
        applyRva = entry;
        ++applyHits;
        break;
    }
    if (applyHits != 1u) return false;

    // Validate all code entry prologues with hde64
    std::string pV4, pWN, pWB, pAN, pSP, pFA;
    if (!ValidatePrologueHde64(pe, v4Rva, pV4, out.hdeDecodedInsns) ||
        !ValidatePrologueHde64(pe, nearestRva, pWN, out.hdeDecodedInsns) ||
        !ValidatePrologueHde64(pe, bilinearRva, pWB, out.hdeDecodedInsns) ||
        !ValidatePrologueHde64(pe, applyRva, pAN, out.hdeDecodedInsns) ||
        !ValidatePrologueHde64(pe, setPosRva, pSP, out.hdeDecodedInsns) ||
        !ValidatePrologueHde64(pe, fillAlphaRva, pFA, out.hdeDecodedInsns)) {
        return false;
    }

    out.rvas["Liquify.VtableSlot4"] = v4Rva;
    out.rvas["Liquify.WarpNearest"] = nearestRva;
    out.rvas["Liquify.WarpBilinear"] = bilinearRva;
    out.rvas["Liquify.ApplyNearest"] = applyRva;
    out.rvas["Accessor.SetPos"] = setPosRva;
    out.rvas["Accessor.GetFillAlpha"] = fillAlphaRva;

    out.codePrologues["Liquify.VtableSlot4"] = pV4;
    out.codePrologues["Liquify.WarpNearest"] = pWN;
    out.codePrologues["Liquify.WarpBilinear"] = pWB;
    out.codePrologues["Liquify.ApplyNearest"] = pAN;
    out.codePrologues["Accessor.SetPos"] = pSP;
    out.codePrologues["Accessor.GetFillAlpha"] = pFA;
    out.moduleMask |= kModLiquify;

    // Also resolve PWVOffscreenAccessor virtual destructor (vtable[0]) if accVtableRva is present!
    if (accVtableRva) {
        uint64_t accDtorVa = 0;
        const uint8_t* dp = pe.PtrAtRva(accVtableRva, 8);
        if (dp && SafeCopy(&accDtorVa, dp, 8) && accDtorVa > pb + pe.textBegin && accDtorVa < pb + pe.textEnd) {
            const uint32_t dtorRva = static_cast<uint32_t>(accDtorVa - pb);
            std::string pDtor;
            if (ValidatePrologueHde64(pe, dtorRva, pDtor, out.hdeDecodedInsns)) {
                out.rvas["Accessor.VtableDtor"] = dtorRva;
                out.codePrologues["Accessor.VtableDtor"] = pDtor;
                out.moduleMask |= kModAccessorApi;
            }
        }
    }
    return true;
}

bool DefaultCachePath(const std::string& sha256, wchar_t (&outPath)[MAX_PATH + 64]) noexcept {
    if (sha256.size() < 16) return false;
    wchar_t localApp[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, MAX_PATH);
    if (!n || n >= MAX_PATH - 96) return false;
    wchar_t root[MAX_PATH + 32]{};
    swprintf_s(root, L"%s\\CSPPlus", localApp);
    CreateDirectoryW(root, nullptr);
    wchar_t profDir[MAX_PATH + 48]{};
    swprintf_s(profDir, L"%s\\profiles", root);
    CreateDirectoryW(profDir, nullptr);
    wchar_t shaW[80]{};
    for (size_t i = 0; i < sha256.size() && i + 1 < _countof(shaW); ++i) {
        shaW[i] = static_cast<wchar_t>(static_cast<unsigned char>(sha256[i]));
    }
    return swprintf_s(outPath, L"%s\\auto_%s.json", profDir, shaW) > 0;
}

struct GlobalL2State {
    std::mutex mutex;
    std::atomic<bool> attempted{false};
    std::atomic<bool> recognized{false};
    std::atomic<bool> fromCache{false};
    std::atomic<uint32_t> moduleMask{0};
    std::atomic<uint32_t> iatCount{0};
    std::atomic<uint32_t> rttiCount{0};
    std::atomic<uint32_t> totalRvas{0};
    L2AutoProfile active{};
    bool hasActive = false;
};

GlobalL2State& State() noexcept {
    static GlobalL2State s;
    return s;
}

} // namespace

bool ResolveFromPe(
    const uint8_t* imageBase,
    size_t imageSize,
    bool isMapped,
    const std::string& hostSha256,
    L2AutoProfile& out) noexcept
{
    out = {};
    out.hostSha256 = hostSha256;
    out.hostFamily = "unknown";

    try {
        PeImage pe{};
        if (!ParsePeImage(imageBase, imageSize, isMapped, pe)) return false;

        out.imageSize = pe.sizeOfImage;
        out.timeDateStamp = pe.timeDateStamp;
        out.textBegin = pe.textBegin;
        out.textEnd = pe.textEnd;
        out.rdataBegin = pe.rdataBegin;
        out.rdataEnd = pe.rdataEnd;
        out.dataBegin = pe.dataBegin;
        out.dataEnd = pe.dataEnd;

        // Module 1 (Gate): Planeswalker RTTI Core — proves genuine CSP / UDM host!
        // Any non-CSP executable (e.g. python.exe, notepad.exe) fails cleanly here with moduleMask == 0!
        struct RttiAnchor { const char* prefix; const char* rtti; };
        static constexpr RttiAnchor kAnchors[] = {
            {"Rtti.PWLiquify",            ".?AVPWLiquify@Planeswalker@@"},
            {"Rtti.PWVOffscreenAccessor", ".?AVPWVOffscreenAccessor@Planeswalker@@"},
            {"Rtti.PWView",               ".?AVPWView@Planeswalker@@"},
            {"Rtti.PWCanvasView",         ".?AVPWCanvasView@Planeswalker@@"},
            {"Rtti.PWWindow",             ".?AVPWWindow@Planeswalker@@"},
        };

        uint32_t liqVt = 0, accVt = 0;
        for (const auto& a : kAnchors) {
            RttiTriple t{};
            if (FindUniqueRttiTriple(pe, a.rtti, t)) {
                out.rvas[std::string(a.prefix) + ".TD"] = t.tdRva;
                out.rvas[std::string(a.prefix) + ".COL"] = t.colRva;
                out.rvas[std::string(a.prefix) + ".Vtable"] = t.vtableRva;
                ++out.rttiResolvedCount;
                if (std::strcmp(a.prefix, "Rtti.PWLiquify") == 0) liqVt = t.vtableRva;
                if (std::strcmp(a.prefix, "Rtti.PWVOffscreenAccessor") == 0) accVt = t.vtableRva;
            }
        }
        if (out.rttiResolvedCount < 3u) {
            // Not a genuine Planeswalker (CSP/UDM) binary -> fail closed with 0 modules!
            out.rvas.clear();
            return false;
        }
        out.recognizedHost = true;
        out.moduleMask |= kModRttiCore;

        // Detect host family (CSP vs UDM) from .rdata marker string (read-only)
        if (const uint8_t* rp = pe.PtrAtRva(pe.rdataBegin, pe.rdataEnd - pe.rdataBegin)) {
            const size_t rlen = pe.rdataEnd - pe.rdataBegin;
            static constexpr char kUdmTag[] = "UDMPaint";
            static constexpr char kCspTag[] = "CLIPStudioPaint";
            bool hasUdm = false, hasCsp = false;
            for (size_t i = 0; i + sizeof(kCspTag) <= rlen; ++i) {
                if (!hasUdm && rp[i] == 'U' && std::memcmp(rp + i, kUdmTag, sizeof(kUdmTag) - 1) == 0) {
                    hasUdm = true;
                }
                if (!hasCsp && rp[i] == 'C' && std::memcmp(rp + i, kCspTag, sizeof(kCspTag) - 1) == 0) {
                    hasCsp = true;
                }
                if (hasUdm && hasCsp) break;
            }
            if (hasUdm) out.hostFamily = "udm";
            else if (hasCsp) out.hostFamily = "csp";
            else out.hostFamily = "planeswalker";
        }

        // Module 0: All 27 PE Import Directory IAT slots
        out.iatResolvedCount = ResolveIatSlots(pe, out);
        if (out.iatResolvedCount >= 24u) {
            out.moduleMask |= kModIat;
        }

        // Module 2 & 3: PWLiquify & PWVOffscreenAccessor hde64 semantic verification
        if (liqVt != 0u) {
            ResolveLiquifyAndAccessorHde64(pe, liqVt, accVt, out);
        }
        return out.recognizedHost && out.moduleMask != 0u;
    } catch (...) {
        out = {};
        return false;
    }
}

std::string SerializeProfileJson(const L2AutoProfile& p) {
    std::ostringstream oss;
    oss << "{\n"
        << "  \"schemaVersion\": " << p.schemaVersion << ",\n"
        << "  \"source\": \"l2_semantic_auto\",\n"
        << "  \"hostSha256\": \"" << p.hostSha256 << "\",\n"
        << "  \"hostFamily\": \"" << p.hostFamily << "\",\n"
        << "  \"imageSize\": " << p.imageSize << ",\n"
        << "  \"timeDateStamp\": " << p.timeDateStamp << ",\n"
        << "  \"moduleMask\": " << p.moduleMask << ",\n"
        << "  \"iatResolvedCount\": " << p.iatResolvedCount << ",\n"
        << "  \"rttiResolvedCount\": " << p.rttiResolvedCount << ",\n"
        << "  \"textBegin\": " << p.textBegin << ",\n"
        << "  \"textEnd\": " << p.textEnd << ",\n"
        << "  \"rdataBegin\": " << p.rdataBegin << ",\n"
        << "  \"rdataEnd\": " << p.rdataEnd << ",\n"
        << "  \"dataBegin\": " << p.dataBegin << ",\n"
        << "  \"dataEnd\": " << p.dataEnd << ",\n"
        << "  \"rvas\": {\n";

    std::vector<std::pair<std::string, uint32_t>> sortedRvas(p.rvas.begin(), p.rvas.end());
    std::sort(sortedRvas.begin(), sortedRvas.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    for (size_t i = 0; i < sortedRvas.size(); ++i) {
        char hexBuf[32]{};
        std::snprintf(hexBuf, sizeof(hexBuf), "0x%x", sortedRvas[i].second);
        oss << "    \"" << sortedRvas[i].first << "\": \"" << hexBuf << "\""
            << (i + 1 < sortedRvas.size() ? ",\n" : "\n");
    }
    oss << "  },\n  \"prologues\": {\n";
    std::vector<std::pair<std::string, std::string>> sortedPro(p.codePrologues.begin(), p.codePrologues.end());
    std::sort(sortedPro.begin(), sortedPro.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    for (size_t i = 0; i < sortedPro.size(); ++i) {
        oss << "    \"" << sortedPro[i].first << "\": \"" << sortedPro[i].second << "\""
            << (i + 1 < sortedPro.size() ? ",\n" : "\n");
    }
    oss << "  }\n}\n";
    return oss.str();
}

bool ParseProfileJson(
    const std::string& jsonText,
    const std::string& expectedSha256,
    uint32_t expectedImageSize,
    uint32_t expectedTimestamp,
    L2AutoProfile& out) noexcept
{
    out = {};
    try {
        auto extractStr = [&](const char* key, std::string& val) -> bool {
            const std::string pat = std::string("\"") + key + "\": \"";
            const size_t pos = jsonText.find(pat);
            if (pos == std::string::npos) return false;
            const size_t start = pos + pat.size();
            const size_t end = jsonText.find('"', start);
            if (end == std::string::npos) return false;
            val = jsonText.substr(start, end - start);
            return true;
        };
        auto extractU32 = [&](const char* key, uint32_t& val) -> bool {
            const std::string pat = std::string("\"") + key + "\": ";
            const size_t pos = jsonText.find(pat);
            if (pos == std::string::npos) return false;
            const char* p = jsonText.c_str() + pos + pat.size();
            char* end = nullptr;
            const unsigned long v = std::strtoul(p, &end, 0);
            if (!end || end == p) return false;
            val = static_cast<uint32_t>(v);
            return true;
        };

        std::string source;
        if (!extractStr("source", source) || source != "l2_semantic_auto") return false;
        if (!extractStr("hostSha256", out.hostSha256)) return false;
        if (!expectedSha256.empty() && out.hostSha256 != expectedSha256) return false;
        extractStr("hostFamily", out.hostFamily);
        if (!extractU32("schemaVersion", out.schemaVersion) || out.schemaVersion != 2u) return false;
        if (!extractU32("imageSize", out.imageSize)) return false;
        if (!extractU32("timeDateStamp", out.timeDateStamp)) return false;
        if (expectedImageSize != 0u && out.imageSize != expectedImageSize) return false;
        if (expectedTimestamp != 0u && out.timeDateStamp != expectedTimestamp) return false;
        if (!extractU32("moduleMask", out.moduleMask) || out.moduleMask == 0u) return false;
        extractU32("iatResolvedCount", out.iatResolvedCount);
        extractU32("rttiResolvedCount", out.rttiResolvedCount);
        extractU32("textBegin", out.textBegin);
        extractU32("textEnd", out.textEnd);
        extractU32("rdataBegin", out.rdataBegin);
        extractU32("rdataEnd", out.rdataEnd);
        extractU32("dataBegin", out.dataBegin);
        extractU32("dataEnd", out.dataEnd);

        auto parseStringMap = [&](const char* blockKey, std::unordered_map<std::string, std::string>& mapOut) -> bool {
            const std::string pat = std::string("\"") + blockKey + "\": {";
            const size_t pos = jsonText.find(pat);
            if (pos == std::string::npos) return false;
            const size_t endBlk = jsonText.find('}', pos + pat.size());
            if (endBlk == std::string::npos) return false;
            size_t cur = pos + pat.size();
            while (cur < endBlk) {
                const size_t k1 = jsonText.find('"', cur);
                if (k1 == std::string::npos || k1 >= endBlk) break;
                const size_t k2 = jsonText.find('"', k1 + 1);
                if (k2 == std::string::npos || k2 >= endBlk) return false;
                const size_t v1 = jsonText.find('"', k2 + 1);
                if (v1 == std::string::npos || v1 >= endBlk) return false;
                const size_t v2 = jsonText.find('"', v1 + 1);
                if (v2 == std::string::npos || v2 >= endBlk) return false;
                mapOut[jsonText.substr(k1 + 1, k2 - k1 - 1)] = jsonText.substr(v1 + 1, v2 - v1 - 1);
                cur = v2 + 1;
            }
            return true;
        };

        std::unordered_map<std::string, std::string> rawRvas;
        if (!parseStringMap("rvas", rawRvas) || rawRvas.empty()) return false;
        for (const auto& kv : rawRvas) {
            char* end = nullptr;
            const unsigned long v = std::strtoul(kv.second.c_str(), &end, 0);
            if (!end || *end != '\0' || v == 0ul) return false;
            out.rvas[kv.first] = static_cast<uint32_t>(v);
        }
        parseStringMap("prologues", out.codePrologues);
        out.recognizedHost = true;
        out.loadedFromCache = true;
        return true;
    } catch (...) {
        out = {};
        return false;
    }
}

bool SaveCacheFile(const L2AutoProfile& profile, const wchar_t* customPath) noexcept {
    try {
        wchar_t pathBuf[MAX_PATH + 64]{};
        const wchar_t* target = customPath;
        if (!target || !target[0]) {
            if (!DefaultCachePath(profile.hostSha256, pathBuf)) return false;
            target = pathBuf;
        }
        const std::string json = SerializeProfileJson(profile);
        FILE* f = nullptr;
        if (_wfopen_s(&f, target, L"wb") != 0 || !f) return false;
        const size_t wr = std::fwrite(json.data(), 1, json.size(), f);
        std::fclose(f);
        return wr == json.size();
    } catch (...) {
        return false;
    }
}

bool LoadCacheFile(
    const std::string& expectedSha256,
    uint32_t expectedImageSize,
    uint32_t expectedTimestamp,
    L2AutoProfile& out,
    const wchar_t* customPath) noexcept
{
    try {
        wchar_t pathBuf[MAX_PATH + 64]{};
        const wchar_t* target = customPath;
        if (!target || !target[0]) {
            if (!DefaultCachePath(expectedSha256, pathBuf)) return false;
            target = pathBuf;
        }
        FILE* f = nullptr;
        if (_wfopen_s(&f, target, L"rb") != 0 || !f) return false;
        std::fseek(f, 0, SEEK_END);
        const long sz = std::ftell(f);
        std::fseek(f, 0, SEEK_SET);
        if (sz <= 0 || sz > 2 * 1024 * 1024) {
            std::fclose(f);
            return false;
        }
        std::string text(static_cast<size_t>(sz), '\0');
        const size_t rd = std::fread(text.data(), 1, text.size(), f);
        std::fclose(f);
        if (rd != text.size()) return false;
        return ParseProfileJson(text, expectedSha256, expectedImageSize, expectedTimestamp, out);
    } catch (...) {
        return false;
    }
}

bool VerifyProloguesAgainstImage(
    const uint8_t* imageBase,
    size_t imageSize,
    bool isMapped,
    const L2AutoProfile& profile) noexcept
{
    try {
        PeImage pe{};
        if (!ParsePeImage(imageBase, imageSize, isMapped, pe)) return false;
        if (pe.sizeOfImage != profile.imageSize || pe.timeDateStamp != profile.timeDateStamp) return false;
        for (const auto& kv : profile.codePrologues) {
            const uint32_t rva = profile.LookupRva(kv.first.c_str());
            if (!rva) return false;
            std::vector<uint8_t> expected;
            if (!HexToBytes(kv.second, expected) || expected.empty()) return false;
            const uint8_t* ptr = pe.PtrAtRva(rva, expected.size());
            std::vector<uint8_t> actual(expected.size(), 0);
            if (!ptr || !SafeCopy(actual.data(), ptr, expected.size())) return false;
            if (actual != expected) return false;
        }
        return true;
    } catch (...) {
        return false;
    }
}

bool IsDevOverrideEnabledForL2() noexcept {
    wchar_t envBuf[16]{};
    const DWORD n = GetEnvironmentVariableW(L"CSPPLUS_ALLOW_DEV_PROFILE_OVERRIDE", envBuf, static_cast<DWORD>(_countof(envBuf)));
    if (n > 0 && n < _countof(envBuf) &&
        (envBuf[0] == L'1' || envBuf[0] == L'y' || envBuf[0] == L'Y' || envBuf[0] == L't' || envBuf[0] == L'T')) {
        return true;
    }
    wchar_t localApp[MAX_PATH]{};
    const DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, MAX_PATH);
    if (len > 0 && len < MAX_PATH - 40) {
        wchar_t sentinel[MAX_PATH + 64]{};
        std::swprintf(sentinel, _countof(sentinel), L"%ls\\CSPPlus\\ENABLE_DEV_PROFILE_OVERRIDE", localApp);
        if (GetFileAttributesW(sentinel) != INVALID_FILE_ATTRIBUTES) {
            return true;
        }
    }
    return false;
}

bool TryResolveOrLoadLive(uintptr_t hostBase, const std::string& hostSha256) noexcept {
    auto& st = State();
    std::lock_guard<std::mutex> lock(st.mutex);
    st.attempted.store(true, std::memory_order_release);
    // S02: Never read or write %LOCALAPPDATA%\CSPPlus\profiles\auto_<sha>.json in production
    // unless explicit developer override is enabled.
    if (!IsDevOverrideEnabledForL2()) {
        st.recognized.store(false, std::memory_order_release);
        return false;
    }
    if (!hostBase || hostSha256.size() < 16) return false;

    const auto* basePtr = reinterpret_cast<const uint8_t*>(hostBase);
    PeImage pe{};
    if (!ParsePeImage(basePtr, 0, true, pe)) return false;

    L2AutoProfile prof{};
    bool ok = false;
    if (LoadCacheFile(hostSha256, pe.sizeOfImage, pe.timeDateStamp, prof) &&
        VerifyProloguesAgainstImage(basePtr, pe.sizeOfImage, true, prof)) {
        ok = true;
    } else if (ResolveFromPe(basePtr, pe.sizeOfImage, true, hostSha256, prof)) {
        SaveCacheFile(prof);
        ok = true;
    }

    if (!ok) {
        st.recognized.store(false, std::memory_order_release);
        return false;
    }

    st.active = std::move(prof);
    st.hasActive = true;
    st.recognized.store(true, std::memory_order_release);
    st.fromCache.store(st.active.loadedFromCache, std::memory_order_release);
    st.moduleMask.store(st.active.moduleMask, std::memory_order_release);
    st.iatCount.store(st.active.iatResolvedCount, std::memory_order_release);
    st.rttiCount.store(st.active.rttiResolvedCount, std::memory_order_release);
    st.totalRvas.store(static_cast<uint32_t>(st.active.rvas.size()), std::memory_order_release);
    return true;
}

Status GetStatus() noexcept {
    auto& st = State();
    Status s{};
    s.attempted = st.attempted.load(std::memory_order_acquire);
    s.recognizedHost = st.recognized.load(std::memory_order_acquire);
    s.loadedFromCache = st.fromCache.load(std::memory_order_acquire);
    s.moduleMask = st.moduleMask.load(std::memory_order_acquire);
    s.iatResolvedCount = st.iatCount.load(std::memory_order_acquire);
    s.rttiResolvedCount = st.rttiCount.load(std::memory_order_acquire);
    s.totalRvas = st.totalRvas.load(std::memory_order_acquire);
    return s;
}

const L2AutoProfile* ActiveProfile() noexcept {
    auto& st = State();
    std::lock_guard<std::mutex> lock(st.mutex);
    return st.hasActive ? &st.active : nullptr;
}

void Write(FILE* f) noexcept {
    if (!f) return;
    const Status s = GetStatus();
    std::fprintf(f,
        "{\"attempted\":%s,\"recognized\":%s,\"from_cache\":%s,\"module_mask\":%u,"
        "\"iat_resolved\":%u,\"rtti_resolved\":%u,\"total_rvas\":%u}",
        s.attempted ? "true" : "false",
        s.recognizedHost ? "true" : "false",
        s.loadedFromCache ? "true" : "false",
        s.moduleMask, s.iatResolvedCount, s.rttiResolvedCount, s.totalRvas);
}

} // namespace BrushLabSemanticL2
