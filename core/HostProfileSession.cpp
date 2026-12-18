#include "HostProfileSession.h"
#include "HostProfileV2Loader.h"
#include "T1RuntimeScanner.h"
#include <wincrypt.h>
#include <atomic>
#include <mutex>
#include <vector>
#pragma comment(lib, "advapi32.lib")

extern void CspIdleLog(const char* text);

namespace CspProfileV2 {
namespace {

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

std::wstring GetModuleDirectory(HMODULE mod) {
    std::vector<wchar_t> buf(32768, L'\0');
    const DWORD n = GetModuleFileNameW(mod, buf.data(), static_cast<DWORD>(buf.size()));
    if (!n || n >= buf.size()) return {};
    buf[n] = L'\0';
    wchar_t* slash = wcsrchr(buf.data(), L'\\');
    if (!slash) return {};
    slash[1] = L'\0';
    return std::wstring(buf.data());
}

std::wstring GetLocalAppDataCspPlusDir() {
    std::vector<wchar_t> buf(32768, L'\0');
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf.data(), static_cast<DWORD>(buf.size()));
    if (!n || n >= buf.size() - 64) return {};
    std::wstring dir(buf.data(), n);
    dir += L"\\CSPPlus";
    return dir;
}

bool ComputeFileSha256(const std::wstring& path, std::string& hexOut) {
    hexOut.clear();
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    HCRYPTPROV provider = 0;
    HCRYPTHASH hash = 0;
    bool ok = false;
    if (CryptAcquireContextW(&provider, nullptr, nullptr, PROV_RSA_AES, CRYPT_VERIFYCONTEXT) &&
        CryptCreateHash(provider, CALG_SHA_256, 0, 0, &hash)) {
        std::vector<unsigned char> buffer(65536);
        unsigned char digest[32]{};
        DWORD n = 0;
        bool valid = true;
        while (true) {
            if (!ReadFile(f, buffer.data(), static_cast<DWORD>(buffer.size()), &n, nullptr)) {
                valid = false;
                break;
            }
            if (!n) break;
            if (!CryptHashData(hash, buffer.data(), n, 0)) {
                valid = false;
                break;
            }
        }
        DWORD len = 32;
        if (valid && CryptGetHashParam(hash, HP_HASHVAL, digest, &len, 0) && len == 32) {
            char hex[65]{};
            for (int i = 0; i < 32; ++i) sprintf_s(hex + 2 * i, 3, "%02x", digest[i]);
            hexOut.assign(hex, 64);
            ok = true;
        }
    }
    if (hash) CryptDestroyHash(hash);
    if (provider) CryptReleaseContext(provider, 0);
    CloseHandle(f);
    return ok;
}

bool ComputeRuntimeTextSectionSha256(void* hostBase, std::string& hexOut) {
    hexOut.clear();
    if (!hostBase) return false;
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
    HCRYPTPROV provider = 0;
    HCRYPTHASH hash = 0;
    bool ok = false;
    if (CryptAcquireContextW(&provider, nullptr, nullptr, PROV_RSA_AES, CRYPT_VERIFYCONTEXT) &&
        CryptCreateHash(provider, CALG_SHA_256, 0, 0, &hash)) {
        const size_t total = textSec->Misc.VirtualSize;
        const uintptr_t secVa = base + textSec->VirtualAddress;
        std::vector<unsigned char> chunk(65536);
        size_t off = 0;
        bool valid = true;
        while (off < total) {
            const size_t step = (total - off < chunk.size()) ? (total - off) : chunk.size();
            if (!DefaultProcessMemReader(secVa + off, chunk.data(), step) ||
                !CryptHashData(hash, chunk.data(), static_cast<DWORD>(step), 0)) {
                valid = false;
                break;
            }
            off += step;
        }
        unsigned char digest[32]{};
        DWORD len = 32;
        if (valid && CryptGetHashParam(hash, HP_HASHVAL, digest, &len, 0) && len == 32) {
            char hex[65]{};
            for (int i = 0; i < 32; ++i) sprintf_s(hex + 2 * i, 3, "%02x", digest[i]);
            hexOut.assign(hex, 64);
            ok = true;
        }
    }
    if (hash) CryptDestroyHash(hash);
    if (provider) CryptReleaseContext(provider, 0);
    return ok;
}

bool ReadFileUtf8Bounded(const std::wstring& path, std::string& out, size_t maxBytes = 4 * 1024 * 1024) {
    out.clear();
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(f, &sz) || sz.QuadPart <= 0 || static_cast<uint64_t>(sz.QuadPart) > maxBytes) {
        CloseHandle(f);
        return false;
    }
    out.resize(static_cast<size_t>(sz.QuadPart));
    DWORD read = 0;
    const BOOL ok = ReadFile(f, out.data(), static_cast<DWORD>(out.size()), &read, nullptr);
    CloseHandle(f);
    if (!ok || read != out.size()) {
        out.clear();
        return false;
    }
    // Strip UTF-8 BOM if present
    if (out.size() >= 3 &&
        static_cast<unsigned char>(out[0]) == 0xEF &&
        static_cast<unsigned char>(out[1]) == 0xBB &&
        static_cast<unsigned char>(out[2]) == 0xBF) {
        out.erase(0, 3);
    }
    return true;
}

struct SessionState {
    INIT_ONCE stageAOnce = INIT_ONCE_STATIC_INIT;
    INIT_ONCE stageBOnce = INIT_ONCE_STATIC_INIT;
    mutable std::mutex mutex;

    HMODULE selfModule = nullptr;
    std::string exeSha256;
    std::string runtimeCodeHash;
    bool hasProfile = false;
    bool stageBValid = true;
    HostProfileV2 profile;
    CrashGuardSentinel crashGuard;
    std::map<std::string, ModuleStatus> moduleStatuses;

    // Backing strings for C ABI view (populated once in Stage A, immutable thereafter)
    std::string emptyStr;
    HostProfileV2View view{};

    void RefreshViewLocked() noexcept {
        view.structSize = sizeof(HostProfileV2View);
        view.abiVersion = kPluginAbiVersion;
        view.profileRevision = hasProfile ? profile.profileRevision : 0;
        view.source = static_cast<uint32_t>(hasProfile ? profile.source : ProfileSource::None);
        view.family = static_cast<uint32_t>(hasProfile ? profile.host.family : HostFamily::Unknown);
        view.isPackedHost = (hasProfile && profile.host.isPackedHost) ? 1u : 0u;
        view.safeModeActive = crashGuard.GlobalSafeMode() ? 1u : 0u;
        view.hasProfile = hasProfile ? 1u : 0u;
        view.exeSha256 = exeSha256.c_str();
        view.codeSectionHash = !runtimeCodeHash.empty()
                                   ? runtimeCodeHash.c_str()
                                   : (hasProfile ? profile.host.codeSectionHash.c_str() : emptyStr.c_str());
        view.productVersion = hasProfile ? profile.host.productVersion.c_str() : emptyStr.c_str();
        view.displayName = hasProfile ? profile.host.displayName.c_str() : emptyStr.c_str();
        view.profilePathUtf8 = hasProfile ? profile.profilePathUtf8.c_str() : emptyStr.c_str();
        view.rawJsonUtf8 = (hasProfile && !profile.rawJsonUtf8.empty()) ? profile.rawJsonUtf8.c_str() : nullptr;
        view.rawJsonLength = (hasProfile && !profile.rawJsonUtf8.empty())
                                 ? static_cast<uint32_t>(profile.rawJsonUtf8.size())
                                 : 0u;
    }
};

SessionState& State() noexcept {
    static SessionState s;
    return s;
}

// Lock-free mirror of init.lock path for DllMain(DLL_PROCESS_DETACH) normal-exit cleanup.
// Only mutated while State().mutex is held; read lock-free at process detach.
wchar_t gDetachLockPath[1024]{};
std::atomic<bool> gDetachLockArmed{false};

void ArmDetachLockPathLocked(const std::wstring& lockPath) noexcept {
    if (lockPath.empty() || lockPath.size() >= _countof(gDetachLockPath)) {
        gDetachLockArmed.store(false, std::memory_order_release);
        gDetachLockPath[0] = L'\0';
        return;
    }
    wcscpy_s(gDetachLockPath, lockPath.c_str());
    gDetachLockArmed.store(true, std::memory_order_release);
}

HMODULE ResolveSelfModule(HMODULE hint) noexcept {
    if (hint) return hint;
    HMODULE mod = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&ResolveSelfModule), &mod);
    return mod;
}

BOOL CALLBACK RunStageA(PINIT_ONCE, PVOID param, PVOID*) {
    auto& s = State();
    std::lock_guard<std::mutex> lock(s.mutex);
    s.selfModule = ResolveSelfModule(static_cast<HMODULE>(param));

    // 1. Compute host EXE SHA-256 ONCE per process.
    std::vector<wchar_t> exeBuf(32768, L'\0');
    const DWORD exeLen = GetModuleFileNameW(nullptr, exeBuf.data(), static_cast<DWORD>(exeBuf.size()));
    if (exeLen > 0 && exeLen < exeBuf.size()) {
        ComputeFileSha256(std::wstring(exeBuf.data(), exeLen), s.exeSha256);
    }

    // 2. Gather candidate profiles: AppData JSON, Install JSON, Built-in.
    std::vector<HostProfileV2> candidates;
    if (IsValidSha256Hex(s.exeSha256)) {
        const std::wstring wSha = Utf8ToWide(s.exeSha256);

        // Candidate 1: %LOCALAPPDATA%\CSPPlus\profiles\<sha256>.json
        const std::wstring appDataBase = GetLocalAppDataCspPlusDir();
        if (!appDataBase.empty()) {
            const std::wstring p = appDataBase + L"\\profiles\\" + wSha + L".json";
            std::string json;
            if (ReadFileUtf8Bounded(p, json)) {
                HostProfileV2 parsed{};
                std::string err;
                if (ParseHostProfileV2Json(json, parsed, &err)) {
                    parsed.source = ProfileSource::AppDataJson;
                    parsed.profilePathUtf8 = WideToUtf8(p);
                    candidates.push_back(std::move(parsed));
                }
            }
        }

        // Candidate 2: <installDir>\profiles\<sha256>.json
        const std::wstring installDir = GetModuleDirectory(s.selfModule ? s.selfModule : nullptr);
        if (!installDir.empty()) {
            const std::wstring p = installDir + L"profiles\\" + wSha + L".json";
            std::string json;
            if (ReadFileUtf8Bounded(p, json)) {
                HostProfileV2 parsed{};
                std::string err;
                if (ParseHostProfileV2Json(json, parsed, &err)) {
                    parsed.source = ProfileSource::InstallJson;
                    parsed.profilePathUtf8 = WideToUtf8(p);
                    candidates.push_back(std::move(parsed));
                }
            }
        }

        // Candidate 3: Compiled built-in profile (CSP 5.1.5 / 5.1.0 / 5.0.1 / UDM 4.0.5)
        HostProfileV2 builtin{};
        if (TryBuildBuiltinProfileV2(s.exeSha256, builtin)) {
            candidates.push_back(std::move(builtin));
        }

        if (const auto* winner = SelectBestProfileCandidate(candidates, s.exeSha256, kPluginAbiVersion)) {
            s.profile = *winner;
            s.hasProfile = true;
        }
    }

    // 3. Evaluate Crash Guard Sentinel (init.lock + creationTime + per-stage circuit breaker).
    const std::wstring appDataBase = GetLocalAppDataCspPlusDir();
    if (!appDataBase.empty() && IsValidSha256Hex(s.exeSha256)) {
        const std::wstring lockPath = appDataBase + L"\\init.lock";
        const std::wstring statePath = appDataBase + L"\\crash-guard.ini";
        if (s.crashGuard.EvaluateOnStartup(
                lockPath, statePath,
                GetCurrentProcessId(),
                CurrentProcessCreationTime(),
                GetTickCount64(),
                s.exeSha256,
                s.hasProfile ? s.profile.profileRevision : 0u)) {
            ArmDetachLockPathLocked(lockPath);
        }

        // 4. Phase 4 Scan Cache fast-path: ONLY when no official/built-in profile matched
        //    and GlobalSafeMode is inactive.
        if (!s.hasProfile && !s.crashGuard.GlobalSafeMode()) {
            const std::wstring cachePath = appDataBase + L"\\scan-cache\\" + Utf8ToWide(s.exeSha256) + L".json";
            std::string json;
            if (ReadFileUtf8Bounded(cachePath, json)) {
                HostProfileV2 parsed{};
                std::string err;
                if (ParseHostProfileV2Json(json, parsed, &err) &&
                    ToLowerAscii(parsed.host.sha256) == ToLowerAscii(s.exeSha256) &&
                    parsed.minPluginAbi <= kPluginAbiVersion &&
                    parsed.maxPluginAbi >= kPluginAbiVersion) {
                    parsed.source = ProfileSource::ScanCache;
                    parsed.profilePathUtf8 = WideToUtf8(cachePath);
                    s.profile = std::move(parsed);
                    s.hasProfile = true;
                }
            }
        }
    }

    s.RefreshViewLocked();
    s.view.stageAReady = 1;
    return TRUE;
}

BOOL CALLBACK RunStageB(PINIT_ONCE, PVOID param, PVOID*) {
    auto& s = State();
    std::lock_guard<std::mutex> lock(s.mutex);
    void* hostBase = param ? param : reinterpret_cast<void*>(GetModuleHandleW(nullptr));
    s.stageBValid = true;
    if (s.hasProfile && !s.profile.host.codeSectionHash.empty() && IsValidSha256Hex(s.profile.host.codeSectionHash)) {
        std::string computed;
        if (ComputeRuntimeTextSectionSha256(hostBase, computed)) {
            s.runtimeCodeHash = std::move(computed);
            if (ToLowerAscii(s.runtimeCodeHash) != ToLowerAscii(s.profile.host.codeSectionHash)) {
                s.stageBValid = false;
            }
        } else {
            s.stageBValid = false;
        }
    } else if (!s.hasProfile && !s.crashGuard.GlobalSafeMode() &&
               IsValidSha256Hex(s.exeSha256) && hostBase != nullptr) {
        // Phase 4: Strict-unique T1-only runtime fallback scan (<= 150 ms budget).
        HostProfileV2 scanned{};
        std::string json;
        T1ScanDiagnostics diag{};
        const bool ok = ScanLiveHostForT1Fallback(hostBase, s.exeSha256, 150, scanned, json, &diag);
        char msg[256]{};
        sprintf_s(msg,
                  "T1RuntimeScanner: ok=%d elapsed=%llums timedOut=%d idleGate=%d(ic=%u,rt=%u) colorPreview=%d(rp=%u,hwnd=%u)",
                  ok ? 1 : 0,
                  static_cast<unsigned long long>(diag.elapsedMs),
                  diag.timedOut ? 1 : 0,
                  diag.foundIdleGate ? 1 : 0, diag.idleCompareHits, diag.resetTimerHits,
                  diag.foundColorPreview ? 1 : 0, diag.refreshPreviewHits, diag.nativeHwndHits);
        CspIdleLog(msg);
        if (ok) {
            const std::wstring appDataBase = GetLocalAppDataCspPlusDir();
            if (!appDataBase.empty()) {
                std::wstring savedPath;
                if (WriteScanCacheJsonAtomic(appDataBase + L"\\scan-cache", s.exeSha256, json, &savedPath)) {
                    scanned.profilePathUtf8 = WideToUtf8(savedPath);
                }
            }
            s.profile = std::move(scanned);
            s.hasProfile = true;
            s.stageBValid = true;
        }
    }
    s.RefreshViewLocked();
    s.view.stageBReady = 1;
    return TRUE;
}

} // namespace

HostProfileSession& HostProfileSession::Instance() noexcept {
    static HostProfileSession inst;
    return inst;
}

bool HostProfileSession::EnsureStageA(HMODULE selfModule) {
    auto& s = State();
    InitOnceExecuteOnce(&s.stageAOnce, RunStageA, selfModule, nullptr);
    return s.hasProfile;
}

bool HostProfileSession::EnsureStageB(void* hostBase) {
    EnsureStageA(nullptr);
    auto& s = State();
    InitOnceExecuteOnce(&s.stageBOnce, RunStageB, hostBase, nullptr);
    return s.stageBValid;
}

const HostProfileV2View* HostProfileSession::View() const noexcept {
    auto& s = State();
    return &s.view;
}

const HostProfileV2* HostProfileSession::Profile() const noexcept {
    auto& s = State();
    return s.hasProfile ? &s.profile : nullptr;
}

bool HostProfileSession::HasProfile() const noexcept {
    return State().hasProfile;
}

bool HostProfileSession::IsStageBValid() const noexcept {
    return State().stageBValid;
}

const std::string& HostProfileSession::ExeSha256() const noexcept {
    return State().exeSha256;
}

bool HostProfileSession::GlobalSafeMode() const noexcept {
    auto& s = State();
    std::lock_guard<std::mutex> lock(s.mutex);
    return s.crashGuard.GlobalSafeMode();
}

bool HostProfileSession::RecordedCrashOnThisLaunch() const noexcept {
    auto& s = State();
    std::lock_guard<std::mutex> lock(s.mutex);
    return s.crashGuard.RecordedCrashOnThisLaunch();
}

const std::string& HostProfileSession::LastCrashedStage() const noexcept {
    return State().crashGuard.LastCrashedStage();
}

bool HostProfileSession::IsStageBlocked(const char* stage, ModuleTier tier) const noexcept {
    if (!stage || !*stage) return false;
    auto& s = State();
    std::lock_guard<std::mutex> lock(s.mutex);
    return s.crashGuard.IsStageBlocked(stage, tier);
}

void HostProfileSession::EnterStage(const char* stage) {
    if (!stage || !*stage) return;
    auto& s = State();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (s.crashGuard.UpdateStage(stage) && gDetachLockPath[0] != L'\0') {
        gDetachLockArmed.store(true, std::memory_order_release);
    }
}

void HostProfileSession::MarkStartupHealthy() noexcept {
    auto& s = State();
    std::lock_guard<std::mutex> lock(s.mutex);
    s.crashGuard.MarkHealthy();
    gDetachLockArmed.store(false, std::memory_order_release);
}

void HostProfileSession::MarkStartupHealthyOnProcessDetach() noexcept {
    if (gDetachLockArmed.exchange(false, std::memory_order_acq_rel) && gDetachLockPath[0] != L'\0') {
        DeleteFileW(gDetachLockPath);
    }
}

void HostProfileSession::SetModuleStatus(const char* moduleName, ModuleStatus status) {
    if (!moduleName || !*moduleName) return;
    auto& s = State();
    std::lock_guard<std::mutex> lock(s.mutex);
    s.moduleStatuses[moduleName] = status;
}

ModuleStatus HostProfileSession::GetModuleStatus(const char* moduleName) const noexcept {
    if (!moduleName || !*moduleName) return ModuleStatus::Uninitialized;
    auto& s = State();
    std::lock_guard<std::mutex> lock(s.mutex);
    const auto it = s.moduleStatuses.find(moduleName);
    return it != s.moduleStatuses.end() ? it->second : ModuleStatus::Uninitialized;
}

bool HostProfileSession::HasVerifiedModule(const char* moduleName) const noexcept {
    auto& s = State();
    if (!s.hasProfile || !moduleName) return false;
    const auto* mod = s.profile.Module(moduleName);
    return mod && mod->verified;
}

std::string HostProfileSession::FormatHostSummaryLine() const {
    auto& s = State();
    std::lock_guard<std::mutex> lock(s.mutex);
    const std::string shortSha = s.exeSha256.size() >= 12 ? (s.exeSha256.substr(0, 12) + "...") : s.exeSha256;
    char buf[384]{};
    if (s.hasProfile) {
        const char* name = !s.profile.host.displayName.empty() ? s.profile.host.displayName.c_str() : "Unknown";
        sprintf_s(buf, "HostProfile: %s (sha256=%s, rev=%u, source=%s, family=%s, stageB=%s, safemode=%d)",
                  name, shortSha.c_str(), s.profile.profileRevision,
                  ProfileSourceName(s.profile.source), HostFamilyName(s.profile.host.family),
                  s.stageBValid ? "OK" : "MISMATCH",
                  s.crashGuard.GlobalSafeMode() ? 1 : 0);
    } else {
        sprintf_s(buf, "HostProfile: unsupported (sha256=%s, rev=0, source=none, safemode=%d)",
                  shortSha.c_str(), s.crashGuard.GlobalSafeMode() ? 1 : 0);
    }
    return std::string(buf);
}

std::string HostProfileSession::FormatModulesSummaryLine() const {
    auto& s = State();
    std::lock_guard<std::mutex> lock(s.mutex);
    std::string out = "Modules:";
    if (s.moduleStatuses.empty()) {
        out += " none";
        return out;
    }
    for (const auto& kv : s.moduleStatuses) {
        out += " ";
        out += kv.first;
        out += "=";
        out += ModuleStatusName(kv.second);
    }
    return out;
}

} // namespace CspProfileV2

extern "C" CSPPLUS_EXPORT const CspProfileV2::HostProfileV2View* CSPPlus_GetHostProfileV2() {
    auto& sess = CspProfileV2::HostProfileSession::Instance();
    sess.EnsureStageA(nullptr);
    return sess.View();
}

extern "C" CSPPLUS_EXPORT bool CSPPlus_IsStageBlockedBySafeMode(const char* stageName, uint32_t tier) {
    auto& sess = CspProfileV2::HostProfileSession::Instance();
    sess.EnsureStageA(nullptr);
    const auto t = tier <= 3u ? static_cast<CspProfileV2::ModuleTier>(tier) : CspProfileV2::ModuleTier::T2;
    return sess.IsStageBlocked(stageName, t);
}

extern "C" CSPPLUS_EXPORT void CSPPlus_NotifyStageEnter(const char* stageName) {
    auto& sess = CspProfileV2::HostProfileSession::Instance();
    sess.EnsureStageA(nullptr);
    sess.EnterStage(stageName);
}

extern "C" CSPPLUS_EXPORT void CSPPlus_MarkStartupHealthy() {
    auto& sess = CspProfileV2::HostProfileSession::Instance();
    sess.EnsureStageA(nullptr);
    sess.MarkStartupHealthy();
}
