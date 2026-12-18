/*
 * NativeMessageBox.cpp — Host-native PW message box migrated to CspPlusCoreApi.h
 *
 * Strictly internal to CSPPlusCore.dll (invoked in-process by
 * CspPlus::CspPlusHost::ShowNativeMessage; retired cross-DLL export removed).
 */

#include "NativeMessageBox.h"
#include "NativeMessageBoxProfile.h"
#include "CspPlusCoreApi.h"
#include "CspPlusInternal.h"

#include <HostProfile.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <cwchar>
#include <stdexcept>
#include <string>

namespace {

std::atomic<bool> gReady{false};
thread_local bool gDisplaying = false;
constexpr size_t kTextLimit = 16384;

uintptr_t ResolveNativeRva(uintptr_t source) {
    if (CspHost::IsCsp501() || CspHost::IsCsp515()) {
        return CspHost::Rva(source);
    }
    if (CspHost::IsUdm405()) {
        switch (source) {
        case 0x1a38970: return 0x185f520;
        case 0x20e6180: return 0x282ee40;
        case 0x20e61b0: return 0x282ee70;
        case 0x20e7050: return 0x282fd00;
        default: throw std::runtime_error("Unknown native message address");
        }
    }
    if (const uint32_t mapped = CspPlusInternal::LookupCanonical510Rva(static_cast<uint32_t>(source))) {
        return mapped;
    }
    if (CspHost::IsCsp510()) {
        return source;
    }
    throw std::runtime_error("Unmapped native message address");
}

template <class T>
T NativeFn(uintptr_t source) {
    const uintptr_t base = CspPlus::CspPlusHooks::GetBaseAddr();
    const uintptr_t rva = ResolveNativeRva(source);
    if (!base || !rva) throw std::runtime_error("Native message address unavailable");
    return reinterpret_cast<T>(base + rva);
}

bool ValidText(const wchar_t* text) noexcept {
    return text != nullptr && wcsnlen(text, kTextLimit + 1) <= kTextLimit;
}

bool ValidKind(NativeMessageBox::Kind kind) noexcept {
    return static_cast<unsigned>(kind) >= 2u && static_cast<unsigned>(kind) <= 5u;
}

struct NativeString {
    alignas(8) unsigned char data[0x30]{};

    explicit NativeString(const wchar_t* text) {
        NativeFn<void (*)(void*)>(0x20e6180)(data);
        try {
            const auto length = wcslen(text);
            auto* out = NativeFn<wchar_t* (*)(void*, int)>(0x20e7050)(data, static_cast<int>(length));
            if (length && !out) throw std::runtime_error("Native message string allocation failed");
            if (length) std::memcpy(out, text, length * sizeof(wchar_t));
        } catch (...) {
            NativeFn<void (*)(void*)>(0x20e61b0)(data);
            throw;
        }
    }

    ~NativeString() {
        NativeFn<void (*)(void*)>(0x20e61b0)(data);
    }

    NativeString(const NativeString&) = delete;
};

struct ModalScope {
    ModalScope() noexcept { gDisplaying = true; }
    ~ModalScope() noexcept { gDisplaying = false; }
};

bool LocalUiWindow(HWND window) noexcept {
    DWORD pid = 0;
    const DWORD tid = window ? GetWindowThreadProcessId(window, &pid) : 0;
    return tid != 0 && tid == GetCurrentThreadId() && pid == GetCurrentProcessId();
}

struct CallerScope {
    HWND caller = nullptr;
    HWND main = nullptr;
    bool callerEnabled = false;
    bool mainEnabled = false;
    bool valid = false;

    explicit CallerScope(HWND window) noexcept {
        main = CspPlus::CspPlusHost::GetNativeWindowHandle();
        if (!LocalUiWindow(main) || (window && !LocalUiWindow(window))) return;
        caller = (window && window != main) ? window : nullptr;
        mainEnabled = IsWindowEnabled(main) != FALSE;
        if (caller) {
            callerEnabled = IsWindowEnabled(caller) != FALSE;
            if (callerEnabled) EnableWindow(caller, FALSE);
        }
        valid = true;
    }

    ~CallerScope() noexcept {
        if (!valid) return;
        // Preserve a pre-existing Win32 modal owner so the host modal never leaves
        // the main window enabled underneath an outer dialog.
        if (LocalUiWindow(main) && (IsWindowEnabled(main) != FALSE) != mainEnabled) {
            EnableWindow(main, mainEnabled);
        }
        if (caller && LocalUiWindow(caller) && (IsWindowEnabled(caller) != FALSE) != callerEnabled) {
            EnableWindow(caller, callerEnabled);
        }
    }
};

bool MayDisplay(const wchar_t* title, const wchar_t* text, NativeMessageBox::Kind kind) noexcept {
    const bool ok = NativeMessageBox::Available() &&
                    NativeMessageBox::OnUiThread() &&
                    !gDisplaying &&
                    ValidText(title) &&
                    ValidText(text) &&
                    ValidKind(kind);
    if (!ok) {
        CspPlus::CspPlusHost::Log(
            "NativeMessageBox",
            "Unavailable, invalid input, reentrant, or outside host UI thread; action not confirmed.");
    }
    return ok;
}

std::wstring FromUtf8(const char* text) {
    if (!text || strnlen(text, kTextLimit * 4 + 1) > kTextLimit * 4) {
        throw std::runtime_error("Native message UTF-8 input is invalid");
    }
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, nullptr, 0);
    if (size <= 0 || size > static_cast<int>(kTextLimit) + 1) {
        throw std::runtime_error("Native message UTF-8 conversion failed");
    }
    std::wstring result(static_cast<size_t>(size), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, result.data(), size) != size) {
        throw std::runtime_error("Native message UTF-8 conversion failed");
    }
    result.pop_back();
    return result;
}

} // namespace

namespace NativeMessageBox {

void Init() {
    gReady.store(false, std::memory_order_release);
    const uintptr_t base = CspPlus::CspPlusHooks::GetBaseAddr();
    if (!base) return;

    // 1. Profile v2 external JSON hosts (e.g. CSP 5.2.0 / 5.2.1)
    if (CspPlus::CspPlusAddresses::HasProfile() &&
        CspPlus::CspPlusAddresses::IsStageBValid() &&
        CspPlus::CspPlusAddresses::HasVerifiedModule("channelA.core") &&
        CspPlusInternal::LookupCanonical510Rva(0x1a38970) != 0 &&
        CspPlusInternal::LookupCanonical510Rva(0x20e6180) != 0 &&
        CspPlusInternal::LookupCanonical510Rva(0x20e61b0) != 0 &&
        CspPlusInternal::LookupCanonical510Rva(0x20e7050) != 0) {
        gReady.store(true, std::memory_order_release);
        CspPlus::CspPlusHost::Log("NativeMessageBox", "Host-native messages ready (Profile v2).");
        return;
    }

    // 2. Built-in hosts (CSP 5.1.5 / 5.0.1 / 5.1.0 / UDM 4.0.5)
    if (!CspHost::IsSelected()) return;
    auto safeRead = [](uintptr_t p, void* b, size_t n) noexcept {
        return CspPlus::CspPlusHooks::SafeRead(p, b, n);
    };
    if (CspHost::IsCsp515()) {
        const bool ok = Csp515::Check(base, Csp515::Group::Messages, safeRead);
        gReady.store(ok, std::memory_order_release);
        CspPlus::CspPlusHost::Logf("NativeMessageBox", "CSP 5.1.5 host-native messages ready=%d", ok ? 1 : 0);
        return;
    }
    if (CspHost::IsCsp501()) {
        const bool ok = Csp501::Check(base, Csp501::Group::Messages, safeRead);
        gReady.store(ok, std::memory_order_release);
        CspPlus::CspPlusHost::Logf("NativeMessageBox", "CSP 5.0.1 host-native messages ready=%d", ok ? 1 : 0);
        return;
    }

    const auto* guards = CspHost::IsUdm405() ? NativeMessageProfile::udm : NativeMessageProfile::csp;
    const size_t count = CspHost::IsUdm405() ? std::size(NativeMessageProfile::udm) : std::size(NativeMessageProfile::csp);
    std::array<unsigned char, 64> bytes{};
    for (size_t i = 0; i < count; ++i) {
        for (size_t offset = 0; offset < guards[i].size; offset += bytes.size()) {
            const size_t n = (std::min)(bytes.size(), guards[i].size - offset);
            if (!CspPlus::CspPlusHooks::SafeRead(base + guards[i].rva + offset, bytes.data(), n) ||
                std::memcmp(bytes.data(), guards[i].bytes + offset, n) != 0) {
                CspPlus::CspPlusHost::Logf(
                    "NativeMessageBox",
                    "Validation failed at RVA 0x%llx",
                    static_cast<unsigned long long>(guards[i].rva + offset));
                return;
            }
        }
    }
    gReady.store(true, std::memory_order_release);
    CspPlus::CspPlusHost::Log("NativeMessageBox", "Host-native messages ready (built-in profile).");
}

bool Available() {
    return gReady.load(std::memory_order_acquire);
}

bool OnUiThread() {
    const HWND owner = CspPlus::CspPlusHost::GetNativeWindowHandle();
    DWORD process = 0;
    const DWORD thread = owner ? GetWindowThreadProcessId(owner, &process) : 0;
    return thread != 0 && thread == GetCurrentThreadId() && process == GetCurrentProcessId();
}

Result Show(const wchar_t* title, const wchar_t* text, Kind kind) {
    if (!MayDisplay(title, text, kind)) return Result::Unavailable;
    ModalScope scope;
    try {
        NativeString message(text);
        NativeString caption(title);
        const int result = NativeFn<int (*)(void*, void*, int, int, int)>(0x1a38970)(
            message.data, caption.data, 1, static_cast<int>(kind), 0);
        return result == 1 ? Result::Accepted : Result::Cancelled;
    } catch (...) {
        CspPlus::CspPlusHost::Log("NativeMessageBox", "Native message failed; action not confirmed.");
        return Result::Unavailable;
    }
}

Result Confirm(const wchar_t* title, const wchar_t* text, Kind kind) {
    if (!MayDisplay(title, text, kind)) return Result::Unavailable;
    ModalScope scope;
    try {
        NativeString message(text);
        NativeString caption(title);
        const int result = NativeFn<int (*)(void*, void*, int, int, int)>(0x1a38970)(
            message.data, caption.data, 2, static_cast<int>(kind), 0);
        return result == 1 ? Result::Accepted : Result::Cancelled;
    } catch (...) {
        CspPlus::CspPlusHost::Log("NativeMessageBox", "Native confirmation failed; action not confirmed.");
        return Result::Unavailable;
    }
}

Result ShowUtf8(const char* title, const char* text, Kind kind) {
    try {
        const auto t = FromUtf8(title);
        const auto s = FromUtf8(text);
        return Show(t.c_str(), s.c_str(), kind);
    } catch (...) {
        CspPlus::CspPlusHost::Log("NativeMessageBox", "Native message UTF-8 conversion failed.");
        return Result::Unavailable;
    }
}

Result ShowUtf8Owned(uintptr_t owner, const char* title, const char* text, Kind kind) {
    if (!Available() || !OnUiThread()) return Result::Unavailable;
    CallerScope caller(reinterpret_cast<HWND>(owner));
    return caller.valid ? ShowUtf8(title, text, kind) : Result::Unavailable;
}

} // namespace NativeMessageBox

namespace CspPlusInternal {

void InitNativeMessageBox() noexcept {
    try {
        NativeMessageBox::Init();
    } catch (...) {
    }
}

int ShowNativeMessageBoxOwned(HWND owner, const wchar_t* title, const wchar_t* text, unsigned kind, bool confirm) noexcept {
    if (!NativeMessageBox::Available() || !NativeMessageBox::OnUiThread()) return 0;
    CallerScope caller(owner);
    if (!caller.valid) return 0;
    const auto k = static_cast<NativeMessageBox::Kind>(kind);
    const auto result = confirm ? NativeMessageBox::Confirm(title, text, k)
                                : NativeMessageBox::Show(title, text, k);
    return result == NativeMessageBox::Result::Accepted ? IDOK
         : result == NativeMessageBox::Result::Cancelled ? IDCANCEL
                                                         : 0;
}

} // namespace CspPlusInternal
