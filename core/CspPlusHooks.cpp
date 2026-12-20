/*
 * CspPlusHooks.cpp — Transactional Inline Hooks, Code Patches & Safe Memory IO
 *
 * Implements CspPlus::CspPlusHooks from the frozen Wave 0 contract
 * (CspPlusCoreApi.h), fusing:
 *  - Transactional MinHook batching with reverse-order rollback & Seal()
 *  - Packed-host-safe VirtualProtectCompat (OpenProcess + VirtualProtectEx)
 *  - Allocation-free ScopedCodeFreeze around executable .text writes
 *  - Non-crashing VirtualQuery + ReadProcessMemory safe memory reads
 *  - Runtime Profile v2 GuardSpec and DataRefSpec verification
 */

#include "CspPlusCoreApi.h"
#include "CspPlusInternal.h"
#include "HostProfileV2Loader.h"

#include <MinHook.h>
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <limits>
#include <mutex>
#include <vector>

extern "C" BOOL WINAPI CspVirtualProtect(LPVOID address, SIZE_T size, DWORD protection, PDWORD previous);

namespace CspPlusInternal {
namespace {
std::atomic<HMODULE> gCoreModule{nullptr};
}

void SetCoreModuleHandle(HMODULE mod) noexcept {
    gCoreModule.store(mod, std::memory_order_release);
}

HMODULE GetCoreModuleHandle() noexcept {
    HMODULE mod = gCoreModule.load(std::memory_order_acquire);
    if (!mod) {
        GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&GetCoreModuleHandle),
            &mod);
        if (mod) {
            gCoreModule.store(mod, std::memory_order_release);
        }
    }
    return mod;
}
} // namespace CspPlusInternal

namespace CspPlus {
namespace {

std::recursive_mutex gPatchMutex;
bool gHookBatch = false;
bool gHookFailed = false;
bool gInitTransaction = false;
std::atomic<bool> gPatchRecoveryFailed{false};
std::vector<void*> gPendingHooks;
std::vector<void*> gQueuedHooks;

// Empty original byte vector denotes a hook activation entry; non-empty denotes
// a CodePatch backup so overlapping hooks & patches unwind in exact reverse order.
struct UndoAction {
    void* address = nullptr;
    std::vector<uint8_t> original;
};
std::vector<UndoAction> gUndoActions;

bool RecordPatchFailure() noexcept {
    if (gInitTransaction) {
        gHookFailed = true;
    }
    return false;
}

bool RemoveOwnedHook(void* target) noexcept {
    const MH_STATUS status = MH_RemoveHook(target);
    if (status != MH_OK && status != MH_ERROR_NOT_CREATED) {
        CspPlusHost::Logf("Hooks", "Rollback MH_RemoveHook(%p) failed: %s", target, MH_StatusToString(status));
        return false;
    }
    return true;
}

bool IsExecutableProtect(DWORD protect) noexcept {
    const DWORD base = protect & 0xFFu;
    return base == PAGE_EXECUTE ||
           base == PAGE_EXECUTE_READ ||
           base == PAGE_EXECUTE_READWRITE ||
           base == PAGE_EXECUTE_WRITECOPY;
}

// Lock-free, heap-allocation-free thread freeze around live executable writes.
struct ScopedCodeFreeze {
    HANDLE threads[256]{};
    size_t count = 0;

    explicit ScopedCodeFreeze(bool active) noexcept {
        if (!active) return;
        const DWORD pid = GetCurrentProcessId();
        const DWORD tid = GetCurrentThreadId();
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (snap == INVALID_HANDLE_VALUE) return;
        THREADENTRY32 te{};
        te.dwSize = sizeof(te);
        if (Thread32First(snap, &te)) {
            do {
                if (te.dwSize >= FIELD_OFFSET(THREADENTRY32, th32OwnerProcessID) + sizeof(te.th32OwnerProcessID) &&
                    te.th32OwnerProcessID == pid && te.th32ThreadID != tid) {
                    if (count >= 256) break;
                    HANDLE h = OpenThread(THREAD_SUSPEND_RESUME, FALSE, te.th32ThreadID);
                    if (h != nullptr) {
                        if (SuspendThread(h) != static_cast<DWORD>(-1)) {
                            threads[count++] = h;
                        } else {
                            CloseHandle(h);
                        }
                    }
                }
                te.dwSize = sizeof(te);
            } while (Thread32Next(snap, &te));
        }
        CloseHandle(snap);
    }

    ~ScopedCodeFreeze() noexcept {
        for (size_t i = 0; i < count; ++i) {
            ResumeThread(threads[i]);
            CloseHandle(threads[i]);
        }
    }

    ScopedCodeFreeze(const ScopedCodeFreeze&) = delete;
    ScopedCodeFreeze& operator=(const ScopedCodeFreeze&) = delete;
};

} // namespace

uintptr_t CspPlusHooks::GetBaseAddr() noexcept {
    return reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
}

HMODULE CspPlusHooks::GetCoreModule() noexcept {
    return CspPlusInternal::GetCoreModuleHandle();
}

bool CspPlusHooks::VirtualProtectCompat(void* address, size_t size, DWORD newProtect, DWORD* oldProtect) noexcept {
    if (!address || size == 0 || !oldProtect) return false;
    return CspVirtualProtect(address, size, newProtect, oldProtect) != FALSE;
}

void CspPlusHooks::Begin() noexcept {
    try {
        std::lock_guard<std::recursive_mutex> lock(gPatchMutex);
        if (gInitTransaction) {
            Abort();
        }
        gHookBatch = true;
        gInitTransaction = true;
        gHookFailed = false;
        gPendingHooks.clear();
        gQueuedHooks.clear();
        gUndoActions.clear();
    } catch (...) {
        gHookFailed = true;
    }
}

bool CspPlusHooks::Hook(void* targetFuncAddr, void* detourFunc, void** outOriginal, HookReg /*reg*/) noexcept {
    try {
        std::lock_guard<std::recursive_mutex> lock(gPatchMutex);
        if (outOriginal) {
            *outOriginal = nullptr;
        }
        MH_STATUS status = MH_Initialize();
        if (!targetFuncAddr || !detourFunc || !outOriginal ||
            !IsPtrValid(targetFuncAddr, 5) ||
            (status != MH_OK && status != MH_ERROR_ALREADY_INITIALIZED)) {
            gHookFailed = true;
            return false;
        }
        if (gInitTransaction) {
            gPendingHooks.reserve(gPendingHooks.size() + 1);
            if (gHookBatch) {
                gQueuedHooks.reserve(gQueuedHooks.size() + 1);
            } else {
                gUndoActions.reserve(gUndoActions.size() + 1);
            }
        }
        status = MH_CreateHook(targetFuncAddr, detourFunc, outOriginal);
        if (status == MH_OK) {
            status = gHookBatch ? MH_QueueEnableHook(targetFuncAddr) : MH_EnableHook(targetFuncAddr);
            if (status == MH_OK) {
                if (gInitTransaction) {
                    gPendingHooks.push_back(targetFuncAddr);
                    if (gHookBatch) {
                        gQueuedHooks.push_back(targetFuncAddr);
                    } else {
                        gUndoActions.push_back({targetFuncAddr, {}});
                    }
                }
                return true;
            }
            MH_RemoveHook(targetFuncAddr);
        }
        *outOriginal = nullptr;
        gHookFailed = true;
        CspPlusHost::Logf("Hooks", "Hook(%p) refused: %s", targetFuncAddr, MH_StatusToString(status));
        return false;
    } catch (...) {
        if (outOriginal) *outOriginal = nullptr;
        gHookFailed = true;
        return false;
    }
}

bool CspPlusHooks::HookRva(uint32_t targetRva, void* detourFunc, void** outOriginal, HookReg reg) noexcept {
    if (outOriginal) *outOriginal = nullptr;
    const uintptr_t base = GetBaseAddr();
    if (!targetRva || !base) {
        RecordPatchFailure();
        return false;
    }
    return Hook(reinterpret_cast<void*>(base + targetRva), detourFunc, outOriginal, reg);
}

bool CspPlusHooks::Commit() noexcept {
    try {
        std::lock_guard<std::recursive_mutex> lock(gPatchMutex);
        if (!gInitTransaction) return false;
        if (!gHookFailed && gHookBatch) {
            gUndoActions.reserve(gUndoActions.size() + gQueuedHooks.size());
            for (void* target : gQueuedHooks) {
                gUndoActions.push_back({target, {}});
            }
            const bool applied = gQueuedHooks.empty() || (MH_ApplyQueued() == MH_OK);
            gQueuedHooks.clear();
            if (!applied) {
                gHookFailed = true;
            }
        }
        if (!gHookFailed) {
            gHookBatch = false;
            return true;
        }

        // Rollback in exact reverse order.
        gHookBatch = false;
        gInitTransaction = false;
        bool rollbackClean = true;
        for (auto it = gUndoActions.rbegin(); it != gUndoActions.rend(); ++it) {
            if (it->original.empty()) {
                if (!RemoveOwnedHook(it->address)) {
                    rollbackClean = false;
                }
            } else if (!CodePatch(it->address, it->original.data(), it->original.size())) {
                rollbackClean = false;
                CspPlusHost::Log("Hooks", "Initialization code-patch rollback failed.");
            }
        }
        gUndoActions.clear();
        for (auto it = gPendingHooks.rbegin(); it != gPendingHooks.rend(); ++it) {
            if (!RemoveOwnedHook(*it)) {
                rollbackClean = false;
            }
        }
        gPendingHooks.clear();
        gQueuedHooks.clear();
        if (!rollbackClean) {
            gPatchRecoveryFailed.store(true, std::memory_order_release);
        }
        return false;
    } catch (...) {
        gHookFailed = true;
        return false;
    }
}

void CspPlusHooks::Abort() noexcept {
    try {
        std::lock_guard<std::recursive_mutex> lock(gPatchMutex);
        if (gInitTransaction) {
            gHookFailed = true;
            (void)Commit();
        }
    } catch (...) {
    }
}

bool CspPlusHooks::Seal() noexcept {
    try {
        std::lock_guard<std::recursive_mutex> lock(gPatchMutex);
        if (!gInitTransaction) return false;
        if (gHookBatch || gHookFailed) {
            Abort();
            return false;
        }
        gInitTransaction = false;
        gPendingHooks.clear();
        gQueuedHooks.clear();
        gUndoActions.clear();
        return true;
    } catch (...) {
        return false;
    }
}

bool CspPlusHooks::CodePatch(void* targetAddr, const void* data, size_t dataSize) noexcept {
    try {
        std::lock_guard<std::recursive_mutex> lock(gPatchMutex);
        if (!targetAddr || !data || dataSize == 0 || dataSize > 4096 ||
            !IsPtrValid(targetAddr, dataSize)) {
            return RecordPatchFailure();
        }

        struct Region {
            void* ptr;
            SIZE_T size;
            DWORD protection;
        };
        std::vector<Region> regions;
        std::vector<uint8_t> oldBytes(dataSize);
        if (!SafeRead(reinterpret_cast<uintptr_t>(targetAddr), oldBytes.data(), dataSize)) {
            return RecordPatchFailure();
        }
        if (gInitTransaction) {
            gUndoActions.push_back({targetAddr, oldBytes});
        }

        regions.reserve(2);
        uintptr_t start = reinterpret_cast<uintptr_t>(targetAddr);
        const uintptr_t end = start + dataSize;
        bool anyExecutable = false;

        auto restoreProtections = [&]() noexcept -> bool {
            bool ok = true;
            for (auto it = regions.rbegin(); it != regions.rend(); ++it) {
                DWORD unused = 0;
                if (!VirtualProtectCompat(it->ptr, it->size, it->protection, &unused)) {
                    ok = false;
                }
                MEMORY_BASIC_INFORMATION info{};
                if (!VirtualQuery(it->ptr, &info, sizeof(info)) || info.Protect != it->protection) {
                    ok = false;
                }
            }
            return ok;
        };

        while (start < end) {
            MEMORY_BASIC_INFORMATION info{};
            if (!VirtualQuery(reinterpret_cast<LPCVOID>(start), &info, sizeof(info))) {
                if (!restoreProtections()) gPatchRecoveryFailed.store(true, std::memory_order_release);
                return RecordPatchFailure();
            }
            if (IsExecutableProtect(info.Protect)) {
                anyExecutable = true;
            }
            const SIZE_T n = (std::min)(
                static_cast<SIZE_T>(end - start),
                static_cast<SIZE_T>(reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize - start));
            DWORD previous = 0;
            if (!VirtualProtectCompat(reinterpret_cast<void*>(start), n, PAGE_EXECUTE_READWRITE, &previous)) {
                if (!restoreProtections()) gPatchRecoveryFailed.store(true, std::memory_order_release);
                return RecordPatchFailure();
            }
            regions.push_back({reinterpret_cast<void*>(start), n, previous});
            start += n;
        }

        SIZE_T written = 0;
        bool writeOk = false;
        {
            ScopedCodeFreeze freeze(anyExecutable);
            writeOk = WriteProcessMemory(GetCurrentProcess(), targetAddr, data, dataSize, &written) &&
                      written == dataSize;
            if (writeOk) {
                writeOk = FlushInstructionCache(GetCurrentProcess(), targetAddr, dataSize) != FALSE;
            }
        }
        const bool protectionOk = restoreProtections();
        if (writeOk && protectionOk) {
            return true;
        }

        // Recovery path on partial write or protection restore failure.
        bool writable = true;
        for (const auto& r : regions) {
            DWORD ignored = 0;
            if (!VirtualProtectCompat(r.ptr, r.size, PAGE_EXECUTE_READWRITE, &ignored)) {
                writable = false;
            }
        }
        bool recovered = false;
        if (writable) {
            ScopedCodeFreeze freeze(anyExecutable);
            recovered = WriteProcessMemory(GetCurrentProcess(), targetAddr, oldBytes.data(), dataSize, &written) &&
                        written == dataSize;
            if (!FlushInstructionCache(GetCurrentProcess(), targetAddr, dataSize)) {
                recovered = false;
            }
        }
        if (!restoreProtections()) {
            recovered = false;
        }
        if (!recovered) {
            gPatchRecoveryFailed.store(true, std::memory_order_release);
            CspPlusHost::Log("Hooks", "Code patch recovery incomplete; restart host before changing settings.");
        }
        return RecordPatchFailure();
    } catch (...) {
        return RecordPatchFailure();
    }
}

bool CspPlusHooks::CodePatchRva(uint32_t targetRva, const void* data, size_t dataSize) noexcept {
    const uintptr_t base = GetBaseAddr();
    if (!targetRva || !base) {
        return RecordPatchFailure();
    }
    return CodePatch(reinterpret_cast<void*>(base + targetRva), data, dataSize);
}

bool CspPlusHooks::PatchStateHealthy() noexcept {
    return !gPatchRecoveryFailed.load(std::memory_order_acquire);
}

bool CspPlusHooks::IsPtrValid(uintptr_t address, size_t size) noexcept {
    if (!address || size == 0) return false;
    if (address > (std::numeric_limits<uintptr_t>::max)() - size) return false;
    uintptr_t cur = address;
    const uintptr_t end = address + size;
    while (cur < end) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<LPCVOID>(cur), &mbi, sizeof(mbi)) != sizeof(mbi)) {
            return false;
        }
        if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS))) {
            return false;
        }
        const DWORD p = mbi.Protect & 0xFFu;
        if (p != PAGE_READONLY && p != PAGE_READWRITE && p != PAGE_WRITECOPY &&
            p != PAGE_EXECUTE_READ && p != PAGE_EXECUTE_READWRITE && p != PAGE_EXECUTE_WRITECOPY) {
            return false;
        }
        const uintptr_t base = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
        if (mbi.RegionSize > (std::numeric_limits<uintptr_t>::max)() - base) {
            return false;
        }
        const uintptr_t next = base + mbi.RegionSize;
        if (next <= cur) return false;
        cur = (next < end) ? next : end;
    }
    return true;
}

bool CspPlusHooks::SafeRead(uintptr_t address, void* outBuffer, size_t size) noexcept {
    if (!address || !outBuffer || size == 0) return false;
    if (!IsPtrValid(address, size)) return false;
    SIZE_T read = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(address), outBuffer, size, &read) != FALSE &&
           read == size;
}

bool CspPlusHooks::VerifyGuard(const CspProfileV2::GuardSpec& guard) noexcept {
    const uintptr_t base = GetBaseAddr();
    if (!base) return false;
    return CspProfileV2::VerifyGuardAndRead(base, guard, CspProfileV2::DefaultProcessMemReader, nullptr) ==
           CspProfileV2::ModuleStatus::Ready;
}

bool CspPlusHooks::VerifyGuards(const CspProfileV2::GuardSpec* guards, size_t count) noexcept {
    if (count == 0) return true;
    if (!guards) return false;
    const uintptr_t base = GetBaseAddr();
    if (!base) return false;
    for (size_t i = 0; i < count; ++i) {
        if (CspProfileV2::VerifyGuardAndRead(base, guards[i], CspProfileV2::DefaultProcessMemReader, nullptr) !=
            CspProfileV2::ModuleStatus::Ready) {
            return false;
        }
    }
    return true;
}

bool CspPlusHooks::ResolveDataRef(const CspProfileV2::DataRefSpec& ref, void** outAddress) noexcept {
    if (outAddress) *outAddress = nullptr;
    const uintptr_t base = GetBaseAddr();
    if (!base || ref.dataRva == 0) return false;
    if (CspProfileV2::VerifyDataRef(base, ref, CspProfileV2::DefaultProcessMemReader) !=
        CspProfileV2::ModuleStatus::Ready) {
        return false;
    }
    if (outAddress) {
        *outAddress = reinterpret_cast<void*>(base + ref.dataRva);
    }
    return true;
}

} // namespace CspPlus
