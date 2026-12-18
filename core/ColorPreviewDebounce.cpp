#define NOMINMAX
#include "ColorPreviewDebounce.h"
#include "ColorPreviewDebounceMath.h"
#include "ChannelBBindings.h"
#include "CspPlus.h"
#include "NativeBridge.h"
#include <atomic>
#include <cstdio>

namespace ColorPreviewDebounceModule {
namespace {

constexpr UINT_PTR kTimerId = 1u;

using RefreshPreviewFn = void(*)(NativeShared*);

unsigned char* gHost = nullptr;
CspProfileV2::ColorPreviewDebounceBinding gBinding{};
RefreshPreviewFn gOrigRefreshPreview = nullptr;
std::atomic<bool> gHooksInstalled{false};
std::atomic<bool> gShuttingDown{false};
std::atomic<DWORD> gUiThreadId{0};

HWND gTimerHwnd = nullptr;
ColorPreviewDebounceMath::PendingCoalescer<NativeShared> gCoalescer;
thread_local bool tInFlush = false;

inline unsigned char* Bytes(void* p) noexcept {
    return static_cast<unsigned char*>(p);
}

inline void ReleaseNativeShared(NativeShared& sp) noexcept {
    void* ctrl = sp.control;
    sp.object = nullptr;
    sp.control = nullptr;
    if (!ctrl) return;
    auto* uses = reinterpret_cast<volatile LONG*>(Bytes(ctrl) + 8);
    if (InterlockedDecrement(uses) == 0) {
        auto** vtbl = *reinterpret_cast<void(***)(void*)>(ctrl);
        if (vtbl && vtbl[1]) vtbl[1](ctrl);
        auto* weaks = reinterpret_cast<volatile LONG*>(Bytes(ctrl) + 12);
        if (InterlockedDecrement(weaks) == 0) {
            if (vtbl && vtbl[2]) vtbl[2](ctrl);
        }
    }
}

void FlushPendingOnUiThread() noexcept {
    if (!gOrigRefreshPreview) return;
    if (gTimerHwnd) {
        KillTimer(gTimerHwnd, kTimerId);
    }
    NativeShared batch[ColorPreviewDebounceMath::kMaxPendingViews]{};
    const size_t n = gCoalescer.Drain(batch, ColorPreviewDebounceMath::kMaxPendingViews);
    if (n == 0) return;

    if (gShuttingDown.load(std::memory_order_acquire) || !nativeCallbacksActive.load(std::memory_order_acquire)) {
        for (size_t i = 0; i < n; ++i) {
            ReleaseNativeShared(batch[i]);
        }
        return;
    }

    tInFlush = true;
    for (size_t i = 0; i < n; ++i) {
        // Original 0x11b66b0 takes ownership of batch[i] and releases its refcount.
        gOrigRefreshPreview(&batch[i]);
    }
    tInFlush = false;
}

LRESULT CALLBACK DebounceTimerProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_TIMER && wParam == kTimerId) {
        FlushPendingOnUiThread();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool EnsureTimerWindowOnUiThread() noexcept {
    if (gTimerHwnd && IsWindow(gTimerHwnd)) return true;
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&DebounceTimerProc), &self)) {
        return false;
    }
    WNDCLASSW cls{};
    cls.lpfnWndProc = DebounceTimerProc;
    cls.hInstance = self;
    cls.lpszClassName = L"CSPToolPLUS.ColorPreviewDebounce.1";
    if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }
    gTimerHwnd = CreateWindowExW(0, cls.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, self, nullptr);
    return gTimerHwnd != nullptr;
}

bool IsOnHostUiThread() noexcept {
    const DWORD tid = GetCurrentThreadId();
    DWORD known = gUiThreadId.load(std::memory_order_acquire);
    if (known != 0) return tid == known;
    HWND mainHwnd = nullptr;
    if (gHost && gBinding.present && gBinding.rvaNativeWindowHandleGlobal) {
        if (NativeReadable(gHost + gBinding.rvaNativeWindowHandleGlobal, sizeof(HWND))) {
            mainHwnd = *reinterpret_cast<HWND*>(gHost + gBinding.rvaNativeWindowHandleGlobal);
        }
    }
    if (mainHwnd && IsWindow(mainHwnd)) {
        DWORD pid = 0;
        const DWORD mainTid = GetWindowThreadProcessId(mainHwnd, &pid);
        if (pid == GetCurrentProcessId() && mainTid != 0) {
            gUiThreadId.store(mainTid, std::memory_order_release);
            return tid == mainTid;
        }
    }
    return false;
}

void HookToolOptionRefreshPreview(NativeShared* viewSp) {
    if (!gOrigRefreshPreview) return;
    if (!nativeCallbacksActive.load(std::memory_order_acquire) ||
        gShuttingDown.load(std::memory_order_acquire) ||
        tInFlush || !viewSp || !viewSp->object || !viewSp->control ||
        !IsOnHostUiThread()) {
        gOrigRefreshPreview(viewSp);
        return;
    }

    if (!EnsureTimerWindowOnUiThread()) {
        gOrigRefreshPreview(viewSp);
        return;
    }

    const uintptr_t key = reinterpret_cast<uintptr_t>(viewSp->object);
    NativeShared stolen = *viewSp;
    const auto res = gCoalescer.Enqueue(key, stolen, true, tInFlush);
    if (res.action == ColorPreviewDebounceMath::Action::PassThrough) {
        gOrigRefreshPreview(viewSp);
        return;
    }

    // Ownership transferred to gCoalescer; clear caller's stack copy.
    viewSp->object = nullptr;
    viewSp->control = nullptr;

    if (res.replacedOld) {
        NativeShared old = res.oldHandle;
        ReleaseNativeShared(old);
    }

    if (!SetTimer(gTimerHwnd, kTimerId, ColorPreviewDebounceMath::kDefaultDebounceMs, nullptr)) {
        // Never lose a preview update if timer allocation fails.
        FlushPendingOnUiThread();
    }
}

} // namespace

bool InitializeHooks(void* hostBase, const CspProfileV2::ColorPreviewDebounceBinding* binding) noexcept {
    if (gHooksInstalled.load(std::memory_order_acquire)) return true;
    if (!hostBase || !binding || !binding->present) return false;

    gHost = static_cast<unsigned char*>(hostBase);
    gBinding = *binding;
    gShuttingDown.store(false, std::memory_order_release);

    const auto baseAddr = reinterpret_cast<uintptr_t>(hostBase);
    uint8_t actualPrologue[32]{};
    if (CspProfileV2::VerifyGuardAndRead(
            baseAddr, gBinding.guardRefreshPreview, CspProfileV2::DefaultProcessMemReader, actualPrologue) !=
        CspProfileV2::ModuleStatus::Ready) {
        char line[160];
        sprintf_s(line, "ColorPreviewDebounce: byte guard mismatch at 0x%x; skipped.", gBinding.rvaRefreshPreview);
        CspIdleLog(line);
        gBinding = {};
        return false;
    }
    if (gBinding.hasGuardNativeWindowHandle &&
        CspProfileV2::VerifyGuardAndRead(
            baseAddr, gBinding.guardNativeWindowHandle, CspProfileV2::DefaultProcessMemReader, nullptr) !=
        CspProfileV2::ModuleStatus::Ready) {
        CspIdleLog("ColorPreviewDebounce: nativeWindowHandleGlobal DataRef guard mismatch; skipped.");
        gBinding = {};
        return false;
    }
    if (!gBinding.extraGuards.empty() &&
        CspProfileV2::VerifyGuards(baseAddr, gBinding.extraGuards, CspProfileV2::DefaultProcessMemReader) !=
        CspProfileV2::ModuleStatus::Ready) {
        CspIdleLog("ColorPreviewDebounce: extra guard mismatch; skipped.");
        gBinding = {};
        return false;
    }

    if (!InstallNativeHook(
            gHost + gBinding.rvaRefreshPreview,
            reinterpret_cast<void*>(&HookToolOptionRefreshPreview),
            actualPrologue,
            gBinding.guardRefreshPreview.len,
            &gOrigRefreshPreview)) {
        char line[160];
        sprintf_s(line, "ColorPreviewDebounce: failed to install hook at 0x%x.", gBinding.rvaRefreshPreview);
        CspIdleLog(line);
        gBinding = {};
        return false;
    }

    gHooksInstalled.store(true, std::memory_order_release);
    char line[192];
    sprintf_s(line, "ColorPreviewDebounce: active via Profile v2 on 0x%x (55ms trailing debounce for Tool Property brush previews).",
              gBinding.rvaRefreshPreview);
    CspIdleLog(line);
    return true;
}

bool InitializeHooks(void* hostBase) noexcept {
    if (!hostBase || !CspHost::IsCsp515()) return false;
    CspProfileV2::HostProfileV2 prof{};
    CspProfileV2::ColorPreviewDebounceBinding b{};
    if (!CspProfileV2::TryBuildBuiltinProfileV2(Csp515::Hash, prof) ||
        !CspProfileV2::ExtractColorPreviewDebounceBinding(prof, b)) {
        return false;
    }
    return InitializeHooks(hostBase, &b);
}

void Shutdown() noexcept {
    gShuttingDown.store(true, std::memory_order_release);
    const DWORD uiTid = gUiThreadId.load(std::memory_order_acquire);
    if (uiTid == 0 || GetCurrentThreadId() == uiTid) {
        if (gTimerHwnd) {
            KillTimer(gTimerHwnd, kTimerId);
            DestroyWindow(gTimerHwnd);
            gTimerHwnd = nullptr;
        }
        NativeShared batch[ColorPreviewDebounceMath::kMaxPendingViews]{};
        const size_t n = gCoalescer.Drain(batch, ColorPreviewDebounceMath::kMaxPendingViews);
        for (size_t i = 0; i < n; ++i) {
            ReleaseNativeShared(batch[i]);
        }
        if (gHooksInstalled.load(std::memory_order_acquire)) {
            char line[192];
            sprintf_s(line, "ColorPreviewDebounce shutdown: scheduled=%llu coalesced=%llu flushed=%llu",
                      static_cast<unsigned long long>(gCoalescer.ScheduledCount()),
                      static_cast<unsigned long long>(gCoalescer.CoalescedCount()),
                      static_cast<unsigned long long>(gCoalescer.FlushedCount()));
            CspIdleLog(line);
        }
    }
    gHooksInstalled.store(false, std::memory_order_release);
}

} // namespace ColorPreviewDebounceModule
