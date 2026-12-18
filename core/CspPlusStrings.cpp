/*
 * CspPlusStrings.cpp — Native UTF-16 Localized String Registry
 *
 * Implements CspPlus::CspPlusStrings from the frozen Wave 0 contract
 * (CspPlusCoreApi.h). Uses pointer-stable heap storage behind an SRWLOCK so
 * returned const wchar_t* pointers remain valid across concurrent registrations.
 */

#include "CspPlusCoreApi.h"

#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace CspPlus {
namespace {

struct StringRegistry {
    SRWLOCK lock = SRWLOCK_INIT;
    // Keyed by stringId -> vector of (langId, stable heap wstring).
    // Old string buffers are retired into arena so previously returned pointers
    // never dangle even if a key is re-registered.
    std::unordered_map<std::wstring, std::vector<std::pair<LANGID, const std::wstring*>>> entries;
    std::vector<std::unique_ptr<std::wstring>> arena;

    const std::wstring* AllocStable(const wchar_t* value) {
        auto ptr = std::make_unique<std::wstring>(value ? value : L"");
        const std::wstring* raw = ptr.get();
        arena.push_back(std::move(ptr));
        return raw;
    }

    void Register(const wchar_t* stringId, LANGID langId, const wchar_t* value) {
        if (!stringId || !*stringId) return;
        AcquireSRWLockExclusive(&lock);
        const std::wstring* stable = AllocStable(value);
        auto& list = entries[std::wstring(stringId)];
        bool updated = false;
        for (auto& kv : list) {
            if (kv.first == langId) {
                kv.second = stable;
                updated = true;
                break;
            }
        }
        if (!updated) {
            list.emplace_back(langId, stable);
        }
        ReleaseSRWLockExclusive(&lock);
    }

    const wchar_t* Lookup(const wchar_t* stringId, LANGID langId, const wchar_t* fallback) noexcept {
        const wchar_t* fb = fallback ? fallback : L"";
        if (!stringId || !*stringId) return fb;
        try {
            AcquireSRWLockShared(&lock);
            const auto it = entries.find(std::wstring(stringId));
            if (it == entries.end() || it->second.empty()) {
                ReleaseSRWLockShared(&lock);
                return fb;
            }
            const auto& list = it->second;
            const std::wstring* exact = nullptr;
            const std::wstring* primaryMatch = nullptr;
            const std::wstring* defaultMatch = nullptr;
            const LANGID targetPrimary = PRIMARYLANGID(langId);

            for (const auto& kv : list) {
                if (kv.first == langId) {
                    exact = kv.second;
                    break;
                }
                if (kv.first == 0u) {
                    defaultMatch = kv.second;
                } else if (!primaryMatch && targetPrimary != 0u && PRIMARYLANGID(kv.first) == targetPrimary) {
                    primaryMatch = kv.second;
                }
            }
            ReleaseSRWLockShared(&lock);

            if (exact) return exact->c_str();
            if (primaryMatch) return primaryMatch->c_str();
            if (defaultMatch) return defaultMatch->c_str();
            return fb;
        } catch (...) {
            return fb;
        }
    }
};

StringRegistry& Registry() noexcept {
    static StringRegistry reg;
    return reg;
}

} // namespace

const wchar_t* CspPlusStrings::Get(const wchar_t* stringId, const wchar_t* fallback) noexcept {
    return GetForLang(stringId, CspPlusHost::GetHostLanguage(), fallback);
}

const wchar_t* CspPlusStrings::GetForLang(const wchar_t* stringId, LANGID langId, const wchar_t* fallback) noexcept {
    return Registry().Lookup(stringId, langId, fallback);
}

std::wstring CspPlusStrings::GetString(const wchar_t* stringId, const wchar_t* fallback) {
    return std::wstring(Get(stringId, fallback));
}

void CspPlusStrings::Register(const wchar_t* stringId, LANGID langId, const wchar_t* value) {
    Registry().Register(stringId, langId, value);
}

void CspPlusStrings::RegisterBatch(const LocalizedStringEntry* entries, size_t count) {
    if (!entries || count == 0) return;
    for (size_t i = 0; i < count; ++i) {
        if (entries[i].id && *entries[i].id) {
            Registry().Register(entries[i].id, entries[i].langId, entries[i].value);
        }
    }
}

} // namespace CspPlus
