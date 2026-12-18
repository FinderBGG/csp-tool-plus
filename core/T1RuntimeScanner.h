#pragma once
// Phase 4: Strict-Unique T1 Runtime Fallback Scanner + Persistent Scan Cache.
//
// Strictly restricted to T1 low-risk modules (channelB.idleGate and
// channelB.colorPreviewDebounce). Never touches T2/T3 modules.
//
// Safety invariants:
//   1. Hard wall-clock budget <= budgetMs (default 150 ms). If budget expires
//      before scanning 100% of .text, abort cleanly and reject all partial hits
//      (since a duplicate could exist in the unscanned tail).
//   2. Strict uniqueness gate: ONLY accept hit_count == 1 across the entire
//      .text section. Reject 0 hits and >= 2 hits unconditionally.
//   3. Exact enclosing function boundary via PE .pdata (IMAGE_DIRECTORY_ENTRY_EXCEPTION),
//      plus explicit relocatable-prologue template check so inline trampolines
//      never split an instruction or copy a RIP-relative branch/call.
//   4. Emitted Profile v2 JSON passes ParseHostProfileV2Json + atomic persistence
//      to %LOCALAPPDATA%\CSPPlus\scan-cache\<exeSha256>.json.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>
#include "HostProfileV2Loader.h"

namespace CspProfileV2 {

struct T1RuntimeFuncRange {
    uint32_t beginRva = 0;
    uint32_t endRva = 0;
};

struct T1ScanDiagnostics {
    uint64_t elapsedMs = 0;
    bool     timedOut = false;
    bool     foundIdleGate = false;
    bool     foundColorPreview = false;
    uint32_t idleCompareHits = 0;
    uint32_t resetTimerHits = 0;
    uint32_t refreshPreviewHits = 0;
    uint32_t nativeHwndHits = 0;
};

namespace detail_t1scan {

inline std::string BytesToHexPattern(const uint8_t* data, size_t len) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(len * 3);
    for (size_t i = 0; i < len; ++i) {
        if (i > 0) out.push_back(' ');
        out.push_back(kHex[(data[i] >> 4) & 0xf]);
        out.push_back(kHex[data[i] & 0xf]);
    }
    return out;
}

inline std::string FormatHex32(uint32_t v) {
    char buf[24]{};
    sprintf_s(buf, "0x%x", v);
    return std::string(buf);
}

inline bool FindEnclosingFunction(
    const std::vector<T1RuntimeFuncRange>& sortedRanges,
    uint32_t rva,
    T1RuntimeFuncRange& out) noexcept
{
    if (sortedRanges.empty()) return false;
    auto it = std::upper_bound(
        sortedRanges.begin(), sortedRanges.end(), rva,
        [](uint32_t key, const T1RuntimeFuncRange& r) { return key < r.beginRva; });
    if (it == sortedRanges.begin()) return false;
    --it;
    if (rva >= it->beginRva && rva < it->endRva) {
        out = *it;
        return true;
    }
    return false;
}

// Verify that resetTimer starts with a known-safe, instruction-aligned,
// RIP-relative-free MSVC x64 prologue of length >= 12 bytes suitable for
// InstallNativeHook trampoline copying.
inline uint8_t MatchSafeResetTimerPrologue(const uint8_t* bytes, size_t avail) noexcept {
    if (!bytes || avail < 14) return 0;
    // Template A (CSP 5.1.5 style):
    //   48 89 5c 24 08   mov [rsp+8], rbx
    //   57               push rdi
    //   48 83 ec XX      sub rsp, imm8
    //   48 8b d9         mov rbx, rcx
    // Total = 13 bytes (exact instruction boundary, 0 RIP-rel).
    if (bytes[0] == 0x48 && bytes[1] == 0x89 && bytes[2] == 0x5c && bytes[3] == 0x24 &&
        bytes[4] == 0x08 && bytes[5] == 0x57 && bytes[6] == 0x48 && bytes[7] == 0x83 &&
        bytes[8] == 0xec && bytes[10] == 0x48 && bytes[11] == 0x8b && bytes[12] == 0xd9) {
        return 13;
    }
    // Template B (CSP 5.2.0 style):
    //   40 53            push rbx
    //   48 83 ec XX      sub rsp, imm8
    //   48 8b d9         mov rbx, rcx
    //   48 8d 4c 24 XX   lea rcx, [rsp+imm8]
    // Total = 14 bytes (exact instruction boundary, 0 RIP-rel).
    if (bytes[0] == 0x40 && bytes[1] == 0x53 && bytes[2] == 0x48 && bytes[3] == 0x83 &&
        bytes[4] == 0xec && bytes[6] == 0x48 && bytes[7] == 0x8b && bytes[8] == 0xd9 &&
        bytes[9] == 0x48 && bytes[10] == 0x8d && bytes[11] == 0x4c && bytes[12] == 0x24) {
        return 14;
    }
    // Template C (variant with sub rsp, imm32):
    //   40 53               push rbx
    //   48 81 ec XX XX 00 00 sub rsp, imm32
    //   48 8b d9            mov rbx, rcx
    // Total = 12 bytes (exact instruction boundary, 0 RIP-rel).
    if (bytes[0] == 0x40 && bytes[1] == 0x53 && bytes[2] == 0x48 && bytes[3] == 0x81 &&
        bytes[4] == 0xec && bytes[7] == 0x00 && bytes[8] == 0x00 &&
        bytes[9] == 0x48 && bytes[10] == 0x8b && bytes[11] == 0xd9) {
        return 12;
    }
    return 0;
}

inline bool BuildScanCacheJson(
    const std::string& exeSha256,
    bool hasIdleGate,
    uint32_t rvaResetTimer,
    const uint8_t* resetPrologue,
    uint8_t resetPrologueLen,
    uint32_t rvaIdleCompare,
    bool hasColorPreview,
    uint32_t rvaRefreshPreview,
    const uint8_t* refreshPrologue,
    uint8_t refreshPrologueLen,
    uint32_t rvaNativeHwndRef,
    uint32_t rvaNativeHwndData,
    std::string& outJson)
{
    if (!hasIdleGate && !hasColorPreview) return false;
    outJson.clear();
    outJson.reserve(2048);

    outJson += "{\n";
    outJson += "  \"schemaVersion\": 2,\n";
    outJson += "  \"profileRevision\": 1,\n";
    outJson += "  \"minPluginAbi\": 2,\n";
    outJson += "  \"maxPluginAbi\": 2,\n";
    outJson += "  \"forceOverride\": false,\n";
    outJson += "  \"host\": {\n";
    outJson += "    \"sha256\": \"" + exeSha256 + "\",\n";
    outJson += "    \"family\": \"unknown\",\n";
    outJson += "    \"version\": \"runtime-t1\",\n";
    outJson += "    \"displayName\": \"CSP/UDM (Runtime T1 Scan)\",\n";
    outJson += "    \"isPacked\": false\n";
    outJson += "  },\n";

    outJson += "  \"dataRefs\": {\n";
    if (hasColorPreview) {
        outJson += "    \"nativeWindowHandleGlobal\": {\n";
        outJson += "      \"dataRva\": \"" + FormatHex32(rvaNativeHwndData) + "\",\n";
        outJson += "      \"refInsnRva\": \"" + FormatHex32(rvaNativeHwndRef) + "\",\n";
        outJson += "      \"refPattern\": \"48 8b 0d ?? ?? ?? ??\",\n";
        outJson += "      \"dispOffset\": 3,\n";
        outJson += "      \"insnLen\": 7\n";
        outJson += "    }\n";
    }
    outJson += "  },\n";

    outJson += "  \"modules\": {\n";
    bool needComma = false;
    if (hasIdleGate) {
        outJson += "    \"channelB.idleGate\": {\n";
        outJson += "      \"tier\": \"T1\",\n";
        outJson += "      \"verified\": true,\n";
        outJson += "      \"rvas\": {\n";
        outJson += "        \"resetTimer\": \"" + FormatHex32(rvaResetTimer) + "\",\n";
        outJson += "        \"idleCompare\": \"" + FormatHex32(rvaIdleCompare) + "\"\n";
        outJson += "      },\n";
        outJson += "      \"guards\": [\n";
        outJson += "        { \"rva\": \"" + FormatHex32(rvaResetTimer) + "\", \"kind\": \"prologue\", \"pattern\": \"" +
                   BytesToHexPattern(resetPrologue, resetPrologueLen) + "\" },\n";
        outJson += "        { \"rva\": \"" + FormatHex32(rvaIdleCompare) + "\", \"kind\": \"patchSite\", \"pattern\": \"48 b9 00 b0 8e f0 1b 00 00 00\" }\n";
        outJson += "      ]\n";
        outJson += "    }";
        needComma = true;
    }
    if (hasColorPreview) {
        if (needComma) outJson += ",\n";
        outJson += "    \"channelB.colorPreviewDebounce\": {\n";
        outJson += "      \"tier\": \"T1\",\n";
        outJson += "      \"verified\": true,\n";
        outJson += "      \"rvas\": {\n";
        outJson += "        \"refreshPreview\": \"" + FormatHex32(rvaRefreshPreview) + "\"\n";
        outJson += "      },\n";
        outJson += "      \"guards\": [\n";
        outJson += "        { \"rva\": \"" + FormatHex32(rvaRefreshPreview) + "\", \"kind\": \"prologue\", \"pattern\": \"" +
                   BytesToHexPattern(refreshPrologue, refreshPrologueLen) + "\" }\n";
        outJson += "      ]\n";
        outJson += "    }";
    }
    outJson += "\n  }\n";
    outJson += "}\n";
    return true;
}

// Core streaming T1 scanner parameterized by a slice reader so it works identically
// over in-memory test buffers (0 copies) and live process .text via 1 MB chunks.
inline bool ScanT1Streaming(
    uint32_t textBaseRva,
    size_t textSize,
    const std::vector<T1RuntimeFuncRange>& sortedPdata,
    const std::function<bool(size_t offset, uint8_t* dst, size_t len)>& readText,
    const std::string& exeSha256,
    uint64_t budgetMs,
    HostProfileV2& outProfile,
    std::string& outJsonUtf8,
    T1ScanDiagnostics* diagOut,
    uint64_t(*clockMsFn)())
{
    T1ScanDiagnostics diag{};
    auto nowMs = clockMsFn ? clockMsFn : []() -> uint64_t { return GetTickCount64(); };
    const uint64_t startMs = nowMs();

    auto finish = [&](bool ok) -> bool {
        diag.elapsedMs = nowMs() - startMs;
        if (diagOut) *diagOut = diag;
        return ok;
    };

    if (!textSize || !IsValidSha256Hex(exeSha256)) return finish(false);
    if (budgetMs == 0) {
        diag.timedOut = true;
        return finish(false);
    }

    // Verified cross-version (CSP 5.1.5 + 5.2.0) strict-unique needles:
    // 1) idleGate.idleCompare: mov rcx, 0x1bf08eb000 (120s in 100ns ticks)
    static constexpr uint8_t kIdleCompare[10] = {
        0x48, 0xb9, 0x00, 0xb0, 0x8e, 0xf0, 0x1b, 0x00, 0x00, 0x00
    };
    // 2) colorPreview.refreshPreview interior SSE copy + mov edx, 8; lea rcx, [rsp+30]; call
    static constexpr uint8_t kRefreshAnchor1[23] = {
        0x0f, 0x28, 0x44, 0x24, 0x40, 0x66, 0x0f, 0x7f, 0x44, 0x24, 0x30,
        0x66, 0x0f, 0x73, 0xd8, 0x08, 0x66, 0x48, 0x0f, 0x7e, 0xc0, 0x48, 0x85
    };
    static constexpr uint8_t kRefreshAnchor2[11] = {
        0xba, 0x08, 0x00, 0x00, 0x00, 0x48, 0x8d, 0x4c, 0x24, 0x30, 0xe8
    };
    static constexpr uint8_t kRefreshPrologue[23] = {
        0x48, 0x89, 0x5c, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x48, 0x89,
        0x4c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x50, 0x48, 0x8b, 0xf1
    };
    // 3) nativeWindowHandleGlobal accessor function:
    //    48 83 ec 28 4c 8b d1 83 fa 07 75 ?? 48 8b 0d disp32 48 85 c9 74
    static constexpr uint8_t kNativeHwndPrefix[11] = {
        0x48, 0x83, 0xec, 0x28, 0x4c, 0x8b, 0xd1, 0x83, 0xfa, 0x07, 0x75
    };

    uint32_t foundIdleCompareRva = 0;
    uint32_t foundRefreshRva = 0;
    uint32_t foundNativeHwndRefRva = 0;
    uint32_t foundNativeHwndDataRva = 0;

    static constexpr size_t kChunkSize = 1024 * 1024; // 1 MB streaming window
    static constexpr size_t kOverlap = 128;
    std::vector<uint8_t> chunk(kChunkSize + kOverlap);

    size_t offset = 0;
    while (offset < textSize) {
        if (nowMs() - startMs >= budgetMs) {
            diag.timedOut = true;
            return finish(false);
        }
        const size_t avail = textSize - offset;
        const size_t readLen = avail < (kChunkSize + kOverlap) ? avail : (kChunkSize + kOverlap);
        if (!readText(offset, chunk.data(), readLen)) {
            return finish(false);
        }
        const size_t scanLimit = avail < kChunkSize ? avail : kChunkSize;
        const uint8_t* buf = chunk.data();

        // Scan 1: idleCompare (anchor on rare byte 0xf0 at index 5)
        if (readLen >= sizeof(kIdleCompare)) {
            size_t pos = 5;
            const size_t maxPos = (std::min)(scanLimit + 5, readLen - sizeof(kIdleCompare) + 6);
            while (pos < maxPos) {
                const void* p = std::memchr(buf + pos, 0xf0, maxPos - pos);
                if (!p) break;
                const size_t hit = static_cast<size_t>(static_cast<const uint8_t*>(p) - buf) - 5;
                if (hit < scanLimit && std::memcmp(buf + hit, kIdleCompare, sizeof(kIdleCompare)) == 0) {
                    ++diag.idleCompareHits;
                    foundIdleCompareRva = textBaseRva + static_cast<uint32_t>(offset + hit);
                }
                pos = hit + 6;
            }
        }

        // Scan 2: colorPreview.refreshPreview (anchor on 0x7f at index 7 inside kRefreshAnchor1)
        static constexpr size_t kRefreshMinSpan = sizeof(kRefreshAnchor1) + 1 + sizeof(kRefreshAnchor2);
        if (readLen >= kRefreshMinSpan) {
            size_t pos = 7;
            const size_t maxPos = (std::min)(scanLimit + 7, readLen - kRefreshMinSpan + 8);
            while (pos < maxPos) {
                const void* p = std::memchr(buf + pos, 0x7f, maxPos - pos);
                if (!p) break;
                const size_t hit = static_cast<size_t>(static_cast<const uint8_t*>(p) - buf) - 7;
                if (hit < scanLimit &&
                    buf[hit + 23] == 0xc0 &&
                    std::memcmp(buf + hit, kRefreshAnchor1, sizeof(kRefreshAnchor1)) == 0) {
                    bool matchedAnchor2 = false;
                    const size_t searchStart = hit + 24;
                    const size_t searchEnd = (std::min)(readLen - sizeof(kRefreshAnchor2), searchStart + 20);
                    for (size_t k = searchStart; k <= searchEnd; ++k) {
                        if (buf[k] == 0xba && std::memcmp(buf + k, kRefreshAnchor2, sizeof(kRefreshAnchor2)) == 0) {
                            matchedAnchor2 = true;
                            break;
                        }
                    }
                    if (matchedAnchor2) {
                        const uint32_t hitRva = textBaseRva + static_cast<uint32_t>(offset + hit);
                        T1RuntimeFuncRange fn{};
                        if (FindEnclosingFunction(sortedPdata, hitRva, fn) &&
                            fn.beginRva >= textBaseRva &&
                            static_cast<size_t>(fn.beginRva - textBaseRva) + sizeof(kRefreshPrologue) <= textSize) {
                            uint8_t pro[sizeof(kRefreshPrologue)]{};
                            if (readText(static_cast<size_t>(fn.beginRva - textBaseRva), pro, sizeof(pro)) &&
                                std::memcmp(pro, kRefreshPrologue, sizeof(kRefreshPrologue)) == 0) {
                                ++diag.refreshPreviewHits;
                                foundRefreshRva = fn.beginRva;
                            }
                        }
                    }
                }
                pos = hit + 8;
            }
        }

        // Scan 3: nativeWindowHandleGlobal accessor (anchor on 0xfa at index 8 inside kNativeHwndPrefix)
        static constexpr size_t kNativeHwndMinSpan = 23;
        if (readLen >= kNativeHwndMinSpan) {
            size_t pos = 8;
            const size_t maxPos = (std::min)(scanLimit + 8, readLen - kNativeHwndMinSpan + 9);
            while (pos < maxPos) {
                const void* p = std::memchr(buf + pos, 0xfa, maxPos - pos);
                if (!p) break;
                const size_t hit = static_cast<size_t>(static_cast<const uint8_t*>(p) - buf) - 8;
                if (hit < scanLimit &&
                    std::memcmp(buf + hit, kNativeHwndPrefix, sizeof(kNativeHwndPrefix)) == 0 &&
                    buf[hit + 12] == 0x48 && buf[hit + 13] == 0x8b && buf[hit + 14] == 0x0d &&
                    buf[hit + 19] == 0x48 && buf[hit + 20] == 0x85 && buf[hit + 21] == 0xc9 &&
                    buf[hit + 22] == 0x74) {
                    int32_t disp = 0;
                    std::memcpy(&disp, buf + hit + 15, 4);
                    const uint32_t refRva = textBaseRva + static_cast<uint32_t>(offset + hit + 12);
                    const int64_t target = static_cast<int64_t>(refRva) + 7 + static_cast<int64_t>(disp);
                    if (target > 0 && target < 0x7fffffffll) {
                        ++diag.nativeHwndHits;
                        foundNativeHwndRefRva = refRva;
                        foundNativeHwndDataRva = static_cast<uint32_t>(target);
                    }
                }
                pos = hit + 9;
            }
        }

        offset += kChunkSize;
    }

    // Final budget check before finalizing
    if (nowMs() - startMs >= budgetMs) {
        diag.timedOut = true;
        return finish(false);
    }

    // Post-pass 1: Resolve idleGate.resetTimer inside [idleCompare, idleCompare + 0x400] ONLY if idleCompareHits == 1.
    bool hasIdleGate = false;
    uint32_t foundResetTimerRva = 0;
    uint8_t resetPrologueBytes[20]{};
    uint8_t resetPrologueLen = 0;
    if (diag.idleCompareHits == 1 && foundIdleCompareRva >= textBaseRva) {
        const size_t icOff = static_cast<size_t>(foundIdleCompareRva - textBaseRva);
        const size_t winLen = (std::min)(static_cast<size_t>(0x400), textSize - icOff);
        if (winLen >= 0x40) {
            std::vector<uint8_t> win(winLen);
            if (readText(icOff, win.data(), winLen)) {
                static constexpr uint8_t kCmp38[6] = {0x83, 0x7b, 0x38, 0x00, 0x74, 0x0b};
                static constexpr uint8_t kZero38[8] = {0x30, 0xc7, 0x43, 0x38, 0x00, 0x00, 0x00, 0x00};
                static constexpr uint8_t kLea40[9] = {0x48, 0x8d, 0x4b, 0x40, 0x48, 0x8d, 0x54, 0x24, 0x20};
                for (size_t j = 0; j + 0x40 <= winLen; ++j) {
                    if (std::memcmp(win.data() + j, kCmp38, sizeof(kCmp38)) == 0 &&
                        win[j + 6] == 0x48 && win[j + 7] == 0x89 &&
                        std::memcmp(win.data() + j + 9, kZero38, sizeof(kZero38)) == 0) {
                        bool hasLea40 = false;
                        for (size_t k = j + 17; k + sizeof(kLea40) <= j + 0x40; ++k) {
                            if (std::memcmp(win.data() + k, kLea40, sizeof(kLea40)) == 0) {
                                hasLea40 = true;
                                break;
                            }
                        }
                        if (hasLea40) {
                            T1RuntimeFuncRange fn{};
                            if (FindEnclosingFunction(sortedPdata, foundIdleCompareRva + static_cast<uint32_t>(j), fn)) {
                                ++diag.resetTimerHits;
                                foundResetTimerRva = fn.beginRva;
                            }
                        }
                    }
                }
                if (diag.resetTimerHits == 1 && foundResetTimerRva >= textBaseRva &&
                    static_cast<size_t>(foundResetTimerRva - textBaseRva) + 20 <= textSize) {
                    if (readText(static_cast<size_t>(foundResetTimerRva - textBaseRva), resetPrologueBytes, 20)) {
                        resetPrologueLen = MatchSafeResetTimerPrologue(resetPrologueBytes, 20);
                        if (resetPrologueLen >= 12) {
                            hasIdleGate = true;
                        }
                    }
                }
            }
        }
    }

    // Post-pass 2: colorPreviewDebounce requires strict uniqueness for BOTH refreshPreview AND nativeWindowHandleGlobal.
    const bool hasColorPreview = (diag.refreshPreviewHits == 1 && diag.nativeHwndHits == 1);
    diag.foundIdleGate = hasIdleGate;
    diag.foundColorPreview = hasColorPreview;

    if (!hasIdleGate && !hasColorPreview) {
        return finish(false);
    }

    // Serialize into standard Profile v2 JSON and round-trip parse to guarantee schema validity.
    // Note: refreshPreview guard uses exact 15-byte RIP-relative-free prefix:
    //   48 89 5c 24 18 | 48 89 74 24 20 | 48 89 4c 24 08 (3 x mov [rsp+disp8], reg).
    std::string json;
    if (!BuildScanCacheJson(
            exeSha256,
            hasIdleGate, foundResetTimerRva, resetPrologueBytes, resetPrologueLen, foundIdleCompareRva,
            hasColorPreview, foundRefreshRva, kRefreshPrologue, 15, foundNativeHwndRefRva, foundNativeHwndDataRva,
            json)) {
        return finish(false);
    }

    HostProfileV2 parsed{};
    std::string err;
    if (!ParseHostProfileV2Json(json, parsed, &err)) {
        return finish(false);
    }
    parsed.source = ProfileSource::ScanCache;
    outProfile = std::move(parsed);
    outJsonUtf8 = std::move(json);
    return finish(true);
}

} // namespace detail_t1scan

inline bool ScanTextBufferForT1Fallback(
    const uint8_t* textBytes,
    size_t textSize,
    uint32_t textBaseRva,
    const std::vector<T1RuntimeFuncRange>& pdataRanges,
    const std::string& exeSha256,
    uint64_t budgetMs,
    HostProfileV2& outProfile,
    std::string& outJsonUtf8,
    T1ScanDiagnostics* diagOut = nullptr,
    uint64_t(*clockMsFn)() = nullptr)
{
    if (!textBytes || !textSize) {
        if (diagOut) *diagOut = T1ScanDiagnostics{};
        return false;
    }
    std::vector<T1RuntimeFuncRange> sorted = pdataRanges;
    std::sort(sorted.begin(), sorted.end(), [](const T1RuntimeFuncRange& a, const T1RuntimeFuncRange& b) {
        return a.beginRva < b.beginRva;
    });
    auto reader = [&](size_t offset, uint8_t* dst, size_t len) -> bool {
        if (offset + len > textSize) return false;
        std::memcpy(dst, textBytes + offset, len);
        return true;
    };
    return detail_t1scan::ScanT1Streaming(
        textBaseRva, textSize, sorted, reader, exeSha256, budgetMs,
        outProfile, outJsonUtf8, diagOut, clockMsFn);
}

inline bool ScanLiveHostForT1Fallback(
    void* hostBase,
    const std::string& exeSha256,
    uint64_t budgetMs,
    HostProfileV2& outProfile,
    std::string& outJsonUtf8,
    T1ScanDiagnostics* diagOut = nullptr)
{
    if (!hostBase || !IsValidSha256Hex(exeSha256)) {
        if (diagOut) *diagOut = T1ScanDiagnostics{};
        return false;
    }
    const auto base = reinterpret_cast<uintptr_t>(hostBase);
    IMAGE_DOS_HEADER dos{};
    if (!DefaultProcessMemReader(base, &dos, sizeof(dos)) || dos.e_magic != IMAGE_DOS_SIGNATURE) return false;
    if (dos.e_lfanew < 0 || dos.e_lfanew > 0x10000) return false;
    IMAGE_NT_HEADERS64 nt{};
    if (!DefaultProcessMemReader(base + static_cast<uintptr_t>(dos.e_lfanew), &nt, sizeof(nt)) ||
        nt.Signature != IMAGE_NT_SIGNATURE) {
        return false;
    }
    const uint16_t numSec = nt.FileHeader.NumberOfSections;
    if (numSec == 0 || numSec > 64) return false;
    const uintptr_t secTable = base + static_cast<uintptr_t>(dos.e_lfanew) +
                               offsetof(IMAGE_NT_HEADERS64, OptionalHeader) + nt.FileHeader.SizeOfOptionalHeader;
    std::vector<IMAGE_SECTION_HEADER> secs(numSec);
    if (!DefaultProcessMemReader(secTable, secs.data(), sizeof(IMAGE_SECTION_HEADER) * numSec)) return false;

    const IMAGE_SECTION_HEADER* textSec = nullptr;
    for (const auto& s : secs) {
        if (std::memcmp(s.Name, ".text\0\0\0", 6) == 0) {
            textSec = &s;
            break;
        }
    }
    if (!textSec || textSec->Misc.VirtualSize == 0 || textSec->Misc.VirtualSize > 256u * 1024u * 1024u) {
        return false;
    }

    // Parse PE Exception Directory (.pdata) for exact x64 RUNTIME_FUNCTION boundaries.
    std::vector<T1RuntimeFuncRange> pdata;
    const auto& excDir = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    if (excDir.VirtualAddress != 0 && excDir.Size >= 12 && excDir.Size <= 32u * 1024u * 1024u) {
        const size_t count = excDir.Size / 12;
        std::vector<uint8_t> raw(count * 12);
        if (DefaultProcessMemReader(base + excDir.VirtualAddress, raw.data(), raw.size())) {
            pdata.reserve(count);
            for (size_t i = 0; i < count; ++i) {
                uint32_t b = 0, e = 0;
                std::memcpy(&b, raw.data() + i * 12, 4);
                std::memcpy(&e, raw.data() + i * 12 + 4, 4);
                if (b == 0 && e == 0) break;
                if (b < e) pdata.push_back({b, e});
            }
            std::sort(pdata.begin(), pdata.end(), [](const T1RuntimeFuncRange& a, const T1RuntimeFuncRange& b) {
                return a.beginRva < b.beginRva;
            });
        }
    }
    if (pdata.empty()) return false;

    const uint32_t textRva = textSec->VirtualAddress;
    const size_t textSize = textSec->Misc.VirtualSize;
    auto reader = [&](size_t offset, uint8_t* dst, size_t len) -> bool {
        if (offset + len > textSize) return false;
        return DefaultProcessMemReader(base + textRva + offset, dst, len);
    };
    return detail_t1scan::ScanT1Streaming(
        textRva, textSize, pdata, reader, exeSha256, budgetMs,
        outProfile, outJsonUtf8, diagOut, nullptr);
}

inline bool WriteScanCacheJsonAtomic(
    const std::wstring& cacheDir,
    const std::string& exeSha256,
    const std::string& jsonUtf8,
    std::wstring* outPath = nullptr)
{
    if (cacheDir.empty() || !IsValidSha256Hex(exeSha256) || jsonUtf8.empty()) return false;
    // Create parent and leaf directories best-effort
    const size_t slash = cacheDir.find_last_of(L"\\/");
    if (slash != std::wstring::npos && slash > 0) {
        CreateDirectoryW(cacheDir.substr(0, slash).c_str(), nullptr);
    }
    CreateDirectoryW(cacheDir.c_str(), nullptr);

    std::wstring wSha(exeSha256.begin(), exeSha256.end());
    std::wstring finalPath = cacheDir;
    if (finalPath.back() != L'\\' && finalPath.back() != L'/') finalPath.push_back(L'\\');
    finalPath += wSha + L".json";
    std::wstring tmpPath = finalPath + L".tmp";

    HANDLE f = CreateFileW(tmpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const BOOL ok = WriteFile(f, jsonUtf8.data(), static_cast<DWORD>(jsonUtf8.size()), &written, nullptr);
    CloseHandle(f);
    if (!ok || written != jsonUtf8.size()) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    if (!MoveFileExW(tmpPath.c_str(), finalPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    if (outPath) *outPath = finalPath;
    return true;
}

} // namespace CspProfileV2
