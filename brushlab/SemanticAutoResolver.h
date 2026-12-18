#pragma once
// Phase 25: Cross-Version Zero-Downtime L2 Semantic Auto-Resolver.
// Activates ONLY when L1 Profile v2 lookup misses an unknown future CSP/UDM EXE SHA-256.
// - Zero hardcoded host RVAs, zero .text code-byte patches, zero external DLL dependencies.
// - Uses compiled-in MinHook hde64 x86-64 instruction decoder for exact instruction-boundary
//   semantic analysis, 1-of-1 uniqueness enforcement, and structural cross-checks.
// - Per-module graceful degradation: any ambiguous/unverified module stays OFF cleanly.
// - Persists verified results to %LOCALAPPDATA%\CSPPlus\profiles\auto_<sha256>.json
//   with full EXE fingerprint (sha256, imageSize, timeDateStamp) + prologue verification.

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <unordered_map>

namespace BrushLabSemanticL2 {

enum ModuleBit : uint32_t {
    kModIat         = 1u << 0, // All 27 USER32/KERNEL32/OLE32 IAT slots from PE Import Directory
    kModRttiCore    = 1u << 1, // Planeswalker RTTI graph (PWView, PWCanvasView, PWWindow, PWVOffscreenAccessor, PWLiquify)
    kModLiquify     = 1u << 2, // PWLiquify WarpNearest / WarpBilinear / ApplyNearest + hde64 getter proof
    kModAccessorApi = 1u << 3, // PWVOffscreenAccessor SetPos / GetFillAlpha / Dtor hde64 prologue proof
};

struct L2AutoProfile {
    bool recognizedHost = false;
    bool loadedFromCache = false;
    uint32_t schemaVersion = 2;
    uint32_t moduleMask = 0;
    uint32_t imageSize = 0;
    uint32_t timeDateStamp = 0;
    uint32_t textBegin = 0;
    uint32_t textEnd = 0;
    uint32_t rdataBegin = 0;
    uint32_t rdataEnd = 0;
    uint32_t dataBegin = 0;
    uint32_t dataEnd = 0;
    uint32_t iatResolvedCount = 0;
    uint32_t rttiResolvedCount = 0;
    uint32_t hdeDecodedInsns = 0;
    std::string hostSha256;
    std::string hostFamily; // "csp", "udm", or "unknown"
    std::string cachePathUtf8;

    // Resolved RVA dictionary (0 hardcoded host RVAs)
    std::unordered_map<std::string, uint32_t> rvas;
    // First 8 bytes of verified code entry prologues (hex) for instant cache re-validation
    std::unordered_map<std::string, std::string> codePrologues;

    uint32_t LookupRva(const char* name) const noexcept {
        if (!name || !*name) return 0u;
        const auto it = rvas.find(name);
        return (it != rvas.end()) ? it->second : 0u;
    }
};

struct Status {
    bool attempted = false;
    bool recognizedHost = false;
    bool loadedFromCache = false;
    uint32_t moduleMask = 0;
    uint32_t iatResolvedCount = 0;
    uint32_t rttiResolvedCount = 0;
    uint32_t totalRvas = 0;
};

// Pure offline/live PE semantic resolver (works on both mapped HMODULE and raw file buffer).
bool ResolveFromPe(
    const uint8_t* imageBase,
    size_t imageSize,
    bool isMapped,
    const std::string& hostSha256,
    L2AutoProfile& out) noexcept;

// Serialize / deserialize L2 auto_<sha256>.json cache.
std::string SerializeProfileJson(const L2AutoProfile& profile);
bool ParseProfileJson(
    const std::string& jsonText,
    const std::string& expectedSha256,
    uint32_t expectedImageSize,
    uint32_t expectedTimestamp,
    L2AutoProfile& out) noexcept;

bool SaveCacheFile(const L2AutoProfile& profile, const wchar_t* customPath = nullptr) noexcept;
bool LoadCacheFile(
    const std::string& expectedSha256,
    uint32_t expectedImageSize,
    uint32_t expectedTimestamp,
    L2AutoProfile& out,
    const wchar_t* customPath = nullptr) noexcept;

// Verify cached code prologues against live memory (returns false if any code target drifted).
bool VerifyProloguesAgainstImage(
    const uint8_t* imageBase,
    size_t imageSize,
    bool isMapped,
    const L2AutoProfile& profile) noexcept;

// Process-wide L2 fallback entry called by BrushHostProfileV2 when L1 profile misses.
bool TryResolveOrLoadLive(uintptr_t hostBase, const std::string& hostSha256) noexcept;

Status GetStatus() noexcept;
const L2AutoProfile* ActiveProfile() noexcept;
void Write(FILE* f) noexcept;

} // namespace BrushLabSemanticL2
