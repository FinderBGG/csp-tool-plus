/*
 * CspPlusAddresses.cpp — Unified Channel A + B HostProfileV2 Address Service
 *
 * Implements CspPlus::CspPlusAddresses from the frozen Wave 0 contract
 * (CspPlusCoreApi.h), backed directly by in-process HostProfileSession.
 */

#include "CspPlusCoreApi.h"
#include "CspPlusInternal.h"
#include "HostProfileSession.h"
#include "HostProfileV2Loader.h"

#include <mutex>
#include <unordered_map>

namespace CspPlusInternal {
namespace {

struct CanonicalCache {
    std::mutex mutex;
    const char* rawJsonPtr = nullptr;
    size_t rawJsonLen = 0;
    std::unordered_map<uint32_t, uint32_t> map510ToHost;

    static bool ParseHexU32(const std::string& text, uint32_t& out) noexcept {
        if (text.empty()) return false;
        const char* p = text.c_str();
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == '\0' || *p == '-') return false;
        int base = 10;
        if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
            base = 16;
            p += 2;
        }
        if (*p == '\0') return false;
        char* end = nullptr;
        const unsigned long long v = std::strtoull(p, &end, base);
        if (!end || *end != '\0' || v > 0xFFFFFFFFull) return false;
        out = static_cast<uint32_t>(v);
        return true;
    }

    uint32_t Lookup(uint32_t canonical510Rva) noexcept {
        if (!canonical510Rva) return 0;
        try {
            const auto* view = CspProfileV2::HostProfileSession::Instance().View();
            if (!view || !view->rawJsonUtf8 || !view->rawJsonLength) return 0;
            std::lock_guard<std::mutex> lock(mutex);
            if (rawJsonPtr != view->rawJsonUtf8 || rawJsonLen != view->rawJsonLength) {
                rawJsonPtr = view->rawJsonUtf8;
                rawJsonLen = view->rawJsonLength;
                map510ToHost.clear();

                CspProfileV2::JsonValue root;
                std::string jsonStr(view->rawJsonUtf8, view->rawJsonLength);
                CspProfileV2::JsonParser parser(jsonStr);
                if (parser.Parse(root) && root.IsObject()) {
                    const auto* mods = root.Field("modules");
                    const auto* core = (mods && mods->IsObject()) ? mods->Field("channelA.core") : nullptr;
                    const auto* consts = (core && core->IsObject()) ? core->Field("constants") : nullptr;
                    const auto* canon = (consts && consts->IsObject()) ? consts->Field("canonicalRvas") : nullptr;
                    if (canon && canon->IsObject()) {
                        for (const auto& kv : canon->objVal) {
                            uint32_t k = 0;
                            uint32_t v = 0;
                            if (!ParseHexU32(kv.first, k)) continue;
                            if (kv.second.IsString() && ParseHexU32(kv.second.strVal, v)) {
                                map510ToHost[k] = v;
                            } else if (kv.second.IsInt() && kv.second.intVal >= 0 &&
                                       kv.second.intVal <= 0xFFFFFFFFll) {
                                map510ToHost[k] = static_cast<uint32_t>(kv.second.intVal);
                            }
                        }
                    }
                }
            }
            const auto it = map510ToHost.find(canonical510Rva);
            return it != map510ToHost.end() ? it->second : 0u;
        } catch (...) {
            return 0u;
        }
    }
};

CanonicalCache& GetCanonicalCache() noexcept {
    static CanonicalCache cache;
    return cache;
}

} // namespace

uint32_t LookupCanonical510Rva(uint32_t canonical510Rva) noexcept {
    return GetCanonicalCache().Lookup(canonical510Rva);
}

} // namespace CspPlusInternal

namespace CspPlus {

const CspProfileV2::HostProfileV2* CspPlusAddresses::Profile() noexcept {
    return CspProfileV2::HostProfileSession::Instance().Profile();
}

const CspProfileV2::HostProfileV2View* CspPlusAddresses::ProfileView() noexcept {
    return CspProfileV2::HostProfileSession::Instance().View();
}

bool CspPlusAddresses::HasProfile() noexcept {
    return CspProfileV2::HostProfileSession::Instance().HasProfile();
}

bool CspPlusAddresses::IsStageBValid() noexcept {
    return CspProfileV2::HostProfileSession::Instance().IsStageBValid();
}

bool CspPlusAddresses::IsPackedHost() noexcept {
    const auto* p = Profile();
    return p != nullptr && p->host.isPackedHost;
}

CspProfileV2::HostFamily CspPlusAddresses::Family() noexcept {
    const auto* p = Profile();
    return p != nullptr ? p->host.family : CspProfileV2::HostFamily::Unknown;
}

std::string_view CspPlusAddresses::ProductVersion() noexcept {
    const auto* p = Profile();
    return p != nullptr ? std::string_view(p->host.productVersion) : std::string_view{};
}

std::string_view CspPlusAddresses::DisplayName() noexcept {
    const auto* p = Profile();
    return p != nullptr ? std::string_view(p->host.displayName) : std::string_view{};
}

std::string_view CspPlusAddresses::ExeSha256() noexcept {
    return std::string_view(CspProfileV2::HostProfileSession::Instance().ExeSha256());
}

const CspProfileV2::ModuleProfile* CspPlusAddresses::Module(const char* moduleName) noexcept {
    if (!moduleName || !*moduleName) return nullptr;
    const auto* p = Profile();
    return p != nullptr ? p->Module(moduleName) : nullptr;
}

bool CspPlusAddresses::HasVerifiedModule(const char* moduleName) noexcept {
    return CspProfileV2::HostProfileSession::Instance().HasVerifiedModule(moduleName);
}

uint32_t CspPlusAddresses::GetModuleRva(const char* moduleName, const char* key, uint32_t fallback) noexcept {
    const auto* mod = Module(moduleName);
    return (mod && key) ? mod->Rva(key, fallback) : fallback;
}

void* CspPlusAddresses::GetModuleAddress(const char* moduleName, const char* key) noexcept {
    const uint32_t rva = GetModuleRva(moduleName, key, 0u);
    const uintptr_t base = CspPlusHooks::GetBaseAddr();
    return (rva && base) ? reinterpret_cast<void*>(base + rva) : nullptr;
}

int64_t CspPlusAddresses::GetModuleIntConst(const char* moduleName, const char* key, int64_t fallback) noexcept {
    const auto* mod = Module(moduleName);
    return (mod && key) ? mod->IntConst(key, fallback) : fallback;
}

uint32_t CspPlusAddresses::GetCoreRva(const char* canonicalName, uint32_t fallback) noexcept {
    if (!canonicalName || !*canonicalName) return fallback;
    if (const auto* mod = Module("channelA.core")) {
        const uint32_t r = mod->Rva(canonicalName, 0u);
        if (r != 0u) return r;
    }
    if (const auto* mod = Module("core")) {
        const uint32_t r = mod->Rva(canonicalName, 0u);
        if (r != 0u) return r;
    }
    return fallback;
}

void* CspPlusAddresses::GetCoreAddress(const char* canonicalName) noexcept {
    const uint32_t rva = GetCoreRva(canonicalName, 0u);
    const uintptr_t base = CspPlusHooks::GetBaseAddr();
    return (rva && base) ? reinterpret_cast<void*>(base + rva) : nullptr;
}

uint64_t CspPlusAddresses::GetResourceId(const char* key, uint64_t fallback) noexcept {
    const auto* p = Profile();
    return (p && key) ? p->Resource(key, fallback) : fallback;
}

uint32_t CspPlusAddresses::GetVtableRva(const char* key, uint32_t fallback) noexcept {
    const auto* p = Profile();
    return (p && key) ? p->Vtable(key, fallback) : fallback;
}

uint32_t CspPlusAddresses::GetOffset(const char* key, uint32_t fallback) noexcept {
    const auto* p = Profile();
    return (p && key) ? p->Offset(key, fallback) : fallback;
}

void* CspPlusAddresses::ResolveDataRef(const char* key) noexcept {
    const auto* p = Profile();
    if (!p || !key) return nullptr;
    const auto* dr = p->DataRef(key);
    if (!dr) return nullptr;
    void* addr = nullptr;
    return CspPlusHooks::ResolveDataRef(*dr, &addr) ? addr : nullptr;
}

bool CspPlusAddresses::IsStageBlocked(const char* stageName, uint32_t tier) noexcept {
    const auto t = tier <= 3u ? static_cast<CspProfileV2::ModuleTier>(tier) : CspProfileV2::ModuleTier::T2;
    return CspProfileV2::HostProfileSession::Instance().IsStageBlocked(stageName, t);
}

void CspPlusAddresses::EnterStage(const char* stageName) noexcept {
    try {
        CspProfileV2::HostProfileSession::Instance().EnterStage(stageName);
    } catch (...) {
    }
}

void CspPlusAddresses::SetModuleStatus(const char* moduleName, uint8_t status) noexcept {
    try {
        const auto s = status <= static_cast<uint8_t>(CspProfileV2::ModuleStatus::InitFailed)
                           ? static_cast<CspProfileV2::ModuleStatus>(status)
                           : CspProfileV2::ModuleStatus::InitFailed;
        CspProfileV2::HostProfileSession::Instance().SetModuleStatus(moduleName, s);
    } catch (...) {
    }
}

uint8_t CspPlusAddresses::GetModuleStatus(const char* moduleName) noexcept {
    return static_cast<uint8_t>(CspProfileV2::HostProfileSession::Instance().GetModuleStatus(moduleName));
}

} // namespace CspPlus
