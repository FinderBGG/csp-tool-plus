#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <functional>
#include "CspPlusFilterClient.h"

// Live rendering inside property callbacks gives smooth real-time GPU feedback
// during continuous slider drags, while honoring two critical host invariants:
//   1. When the host's Preview checkbox is unchecked, callbacks MUST NOT render
//      to dstOff and must return Modify(2) on changes so OK still triggers Restart.
//   2. When Preview is checked and the callback already rendered the new frame
//      to dstOff (or scheduled a short deferred flush for a throttled drag tick),
//      returning NoModify(1) prevents the host from flashing original pixels mid-drag.
class LivePreview {
public:
    static constexpr int kCallbackNoModify = 1;
    static constexpr int kCallbackModify   = 2;

    bool callbacksAllowed = false;
    bool hasPending = false;
    bool (*previewQueryOverride)() = nullptr;
    uint64_t liveFrames = 0, forcedFrames = 0;
    bool failed = false;

    ~LivePreview() { CancelDeferred(); }

    void Reset() {
        CancelDeferred();
        callbacksAllowed = false;
        hasPending = false;
        rendering = false;
        hasFrame = false;
        failed = false;
        lastStart = 0;
        cost = 0;
        liveFrames = 0;
        forcedFrames = 0;
    }

    void CancelDeferred() noexcept {
        if (deferredTimerId != 0) {
            KillTimer(nullptr, deferredTimerId);
            deferredTimerId = 0;
        }
        if (ActiveDeferredSlot() == this) {
            ActiveDeferredSlot() = nullptr;
        }
        deferredRender = nullptr;
    }

    bool IsHostPreviewEnabled() const noexcept {
        if (previewQueryOverride) {
            return previewQueryOverride();
        }
        return CspPlusFilter::IsHostPreviewEnabled();
    }

    template<class Clock, class Render>
    bool Frame(bool force, Clock clock, Render render) {
        if (failed) return false;
        if (force) {
            CancelDeferred();
            hasPending = false;
        }
        const uint64_t now = clock();
        if (rendering || (!force && (!callbacksAllowed || !IsHostPreviewEnabled()))) return true;
        const uint64_t delay = (std::max)(uint64_t(33), (std::min)(uint64_t(200), cost));
        if (!force && hasFrame && now - lastStart < delay) return true;
        rendering = true;
        struct Guard { bool& flag; ~Guard() { flag = false; } } guard{ rendering };
        bool ok = false;
        try { ok = render(); } catch (...) { failed = true; return false; }
        if (!ok) failed = true;
        const uint64_t end = clock();
        cost = end - now;
        lastStart = now;
        hasFrame = true;
        if (force) ++forcedFrames; else ++liveFrames;
        return ok;
    }

    template<class Clock, class Render>
    int HandlePropertyCallback(bool changed, Clock clock, Render render) {
        if (failed) {
            CancelDeferred();
            hasPending = false;
            return kCallbackModify;
        }
        if (!callbacksAllowed) {
            return changed ? kCallbackModify : kCallbackNoModify;
        }
        if (!IsHostPreviewEnabled()) {
            CancelDeferred();
            hasPending = false;
            return changed ? kCallbackModify : kCallbackNoModify;
        }
        if (!changed) {
            return kCallbackNoModify;
        }
        if (rendering) {
            return kCallbackNoModify;
        }
        const uint64_t now = clock();
        const uint64_t delay = (std::max)(uint64_t(15), (std::min)(uint64_t(200), cost));
        if (!hasFrame || (now - lastStart) >= delay) {
            CancelDeferred();
            hasPending = false;
            rendering = true;
            struct Guard { bool& flag; ~Guard() { flag = false; } } guard{ rendering };
            bool ok = false;
            try { ok = render(); } catch (...) { failed = true; return kCallbackModify; }
            if (!ok) { failed = true; return kCallbackModify; }
            const uint64_t end = clock();
            cost = end - now;
            lastStart = now;
            hasFrame = true;
            ++liveFrames;
            return kCallbackNoModify;
        }

        hasPending = true;
        deferredRender = [render]() mutable -> bool { return render(); };
        const uint64_t elapsed = now - lastStart;
        const UINT waitMs = static_cast<UINT>((std::max)(uint64_t(16), (std::min)(uint64_t(60), delay - elapsed)));
        if (deferredTimerId != 0) {
            KillTimer(nullptr, deferredTimerId);
            deferredTimerId = 0;
        }
        ActiveDeferredSlot() = this;
        deferredTimerId = SetTimer(nullptr, 0, waitMs, &LivePreview::DeferredTimerProc);
        if (deferredTimerId == 0) {
            ActiveDeferredSlot() = nullptr;
            deferredRender = nullptr;
            hasPending = false;
            rendering = true;
            struct Guard { bool& flag; ~Guard() { flag = false; } } guard{ rendering };
            bool ok = false;
            try { ok = render(); } catch (...) { failed = true; return kCallbackModify; }
            if (!ok) { failed = true; return kCallbackModify; }
            const uint64_t end = clock();
            cost = end - now;
            lastStart = now;
            hasFrame = true;
            ++liveFrames;
        }
        return kCallbackNoModify;
    }

private:
    static LivePreview*& ActiveDeferredSlot() noexcept {
        static LivePreview* sActive = nullptr;
        return sActive;
    }

    static void CALLBACK DeferredTimerProc(HWND, UINT, UINT_PTR id, DWORD) {
        KillTimer(nullptr, id);
        LivePreview* self = ActiveDeferredSlot();
        if (!self || self->deferredTimerId != id) return;
        self->deferredTimerId = 0;
        ActiveDeferredSlot() = nullptr;
        auto fn = std::move(self->deferredRender);
        self->deferredRender = nullptr;
        if (!self->callbacksAllowed || !self->hasPending || self->failed || self->rendering) {
            self->hasPending = false;
            return;
        }
        if (!self->IsHostPreviewEnabled()) {
            self->hasPending = false;
            return;
        }
        self->hasPending = false;
        if (fn) {
            self->rendering = true;
            struct Guard { bool& flag; ~Guard() { flag = false; } } guard{ self->rendering };
            const uint64_t t0 = GetTickCount64();
            bool ok = false;
            try { ok = fn(); } catch (...) { self->failed = true; return; }
            if (!ok) { self->failed = true; return; }
            const uint64_t t1 = GetTickCount64();
            self->cost = t1 - t0;
            self->lastStart = t0;
            self->hasFrame = true;
            ++self->liveFrames;
        }
    }

    bool rendering = false, hasFrame = false;
    uint64_t lastStart = 0, cost = 0;
    UINT_PTR deferredTimerId = 0;
    std::function<bool()> deferredRender;
};
