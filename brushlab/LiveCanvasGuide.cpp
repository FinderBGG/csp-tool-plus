#include "LiveCanvasGuide.h"
#include "GpuBrushOutlineBus.h"
#include "WindowScope.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <mutex>

namespace BrushLabGuide {
namespace {

constexpr wchar_t CanvasClass[] = L"742DEA58-ED6B-4402-BC11-20DFC6D08040-7BB2F0E3-9D9B-44A7-A305-4E6692276155";
constexpr size_t DisplayLimit = 8192;

bool GpuOutlineDisabledBySentinel() noexcept {
    wchar_t localApp[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, MAX_PATH);
    if (!n || n >= MAX_PATH - 48) return false;
    wchar_t path[MAX_PATH]{};
    swprintf_s(path, L"%s\\CSPPlus\\DISABLE_GPU_OUTLINE", localApp);
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

struct StandaloneOutlineState {
    std::mutex mu;
    HANDLE thread = nullptr;
    HANDLE wakeEvent = nullptr;
    HANDLE detachedEvent = nullptr;
    std::atomic<bool> running{false};
    std::atomic<bool> stopRequested{false};
    std::atomic<bool> pausedForGuide{false};
    std::atomic<bool> surfaceBound{false};
};

StandaloneOutlineState& StandaloneState() noexcept {
    static StandaloneOutlineState* s = new StandaloneOutlineState();
    return *s;
}

void WakeStandaloneOutline() noexcept {
    HANDLE ev = StandaloneState().wakeEvent;
    if (ev) SetEvent(ev);
}

void PauseStandaloneOutlineForGuide() noexcept {
    auto& st = StandaloneState();
    if (!st.running.load(std::memory_order_acquire)) return;
    if (st.detachedEvent) ResetEvent(st.detachedEvent);
    st.pausedForGuide.store(true, std::memory_order_release);
    WakeStandaloneOutline();
    if (st.surfaceBound.load(std::memory_order_acquire) && st.detachedEvent) {
        WaitForSingleObject(st.detachedEvent, 250);
    }
}

void ResumeStandaloneOutlineAfterGuide() noexcept {
    auto& st = StandaloneState();
    st.pausedForGuide.store(false, std::memory_order_release);
    if (st.running.load(std::memory_order_acquire)) {
        BrushLabOutlineBus::SetConsumerEnabled(true);
        WakeStandaloneOutline();
    } else {
        BrushLabOutlineBus::SetConsumerEnabled(false);
    }
}

bool IsPointOnUnoccludedCanvasCore(HWND canvas, POINT screenPt, POINT& outClientPt, RECT& outClientRect) noexcept {
    outClientPt = {};
    outClientRect = {};
    if (!canvas || !IsWindow(canvas) || !IsWindowVisible(canvas)) return false;
    if (!GetClientRect(canvas, &outClientRect) || outClientRect.right <= 0 || outClientRect.bottom <= 0) {
        return false;
    }
    POINT clientPt = screenPt;
    if (!ScreenToClient(canvas, &clientPt)) return false;
    if (clientPt.x < outClientRect.left || clientPt.x >= outClientRect.right ||
        clientPt.y < outClientRect.top || clientPt.y >= outClientRect.bottom) {
        return false;
    }
    // Reject floating palettes, toolbars, scrollbars, or any child/sibling window covering canvas!
    DWORD canvasPid = 0;
    const DWORD canvasTid = GetWindowThreadProcessId(canvas, &canvasPid);
    HWND root = BrushLabInput::RootOwner(canvas);
    HWND hit = WindowFromPoint(screenPt);
    if (hit != canvas) {
        if (!root || hit != root) {
            return false;
        }
    }
    // Also verify child Z-order inside root (catches sibling panels / static labels over canvas even if HTTRANSPARENT).
    if (root && canvas != root) {
        if (BrushLabInput::CanvasDescendant(root, screenPt, canvasTid) != canvas) {
            return false;
        }
    }
    outClientPt = clientPt;
    return true;
}

bool IsCursorOnUnoccludedCanvas(HWND canvas, POINT& outClientPt, RECT& outClientRect) noexcept {
    outClientPt = {};
    outClientRect = {};
    if (!canvas || !IsWindow(canvas) || !IsWindowVisible(canvas)) return false;
    DWORD fgPid = 0;
    HWND fg = GetForegroundWindow();
    if (fg) GetWindowThreadProcessId(fg, &fgPid);
    if (fgPid != GetCurrentProcessId()) return false;
    if (((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0) ||
        ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0) ||
        ((GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0)) {
        return false;
    }
    POINT screenPt{};
    if (!GetCursorPos(&screenPt)) return false;
    if (!IsPointOnUnoccludedCanvasCore(canvas, screenPt, outClientPt, outClientRect)) {
        return false;
    }
    // Reject standard UI chrome cursors (arrow, splitter, I-beam, hand) — critical on UDM root-canvas
    // and when hovering rulers/toolbars/dock borders where the cursor leaves the brush tip!
    if (!BrushLabInput::IsUdmRootCanvasActiveCursor()) {
        return false;
    }
    return true;
}

DWORD WINAPI StandaloneOutlineWorker(void*) noexcept {
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    auto& st = StandaloneState();
    std::unique_ptr<CanvasSurface> surface;
    HWND activeCanvas = nullptr;
    RECT activeClient{};
    uint64_t viewSeq = 1;

    auto detach = [&]() noexcept {
        if (surface) {
            surface->Detach();
            surface.reset();
        }
        if (activeCanvas) {
            if (!st.pausedForGuide.load(std::memory_order_acquire)) {
                BrushLabOutlineBus::SetConsumerCanvas(nullptr);
            }
            activeCanvas = nullptr;
        }
        activeClient = {};
        st.surfaceBound.store(false, std::memory_order_release);
        if (st.detachedEvent) SetEvent(st.detachedEvent);
    };

    while (!st.stopRequested.load(std::memory_order_acquire)) {
        if (st.pausedForGuide.load(std::memory_order_acquire)) {
            if (surface || activeCanvas) detach();
            if (st.detachedEvent) SetEvent(st.detachedEvent);
            WaitForSingleObject(st.wakeEvent, 50);
            continue;
        }

        const auto ol = BrushLabOutlineBus::ReadOutline();
        DWORD waitMs = INFINITE;
        const bool hasGeometry = (ol.vectorGeoId != 0u || ol.spriteId != 0u);
        if (ol.visible && hasGeometry && ol.canvas != nullptr && IsWindow(ol.canvas) &&
            ol.radiusX >= 0.5f && ol.radiusY >= 0.5f) {
            POINT curPt{};
            RECT cr{};
            const bool onCanvas = IsCursorOnUnoccludedCanvas(ol.canvas, curPt, cr);
            if (onCanvas) {
                waitMs = 4; // ~240Hz lock-on while actively displaying >2500px outline on canvas
                const bool needBind = (!surface || activeCanvas != ol.canvas ||
                                       cr.right != activeClient.right || cr.bottom != activeClient.bottom);
                if (needBind) {
                    detach();
                    try {
                        BrushLabPendingPreview::StrokeKey vk{
                            reinterpret_cast<uint64_t>(ol.canvas), ++viewSeq, 1u, 0u
                        };
                        surface = std::make_unique<CanvasSurface>(ol.canvas, cr, vk);
                        activeCanvas = ol.canvas;
                        activeClient = cr;
                        st.surfaceBound.store(true, std::memory_order_release);
                        BrushLabOutlineBus::SetConsumerCanvas(ol.canvas);
                    } catch (...) {
                        detach();
                    }
                }
                if (surface && activeCanvas == ol.canvas) {
                    BrushOutlineOverlay ov{};
                    ov.visible = true;
                    ov.centerX = float(curPt.x);
                    ov.centerY = float(curPt.y);
                    ov.radiusX = ol.radiusX;
                    ov.radiusY = ol.radiusY;
                    ov.angleRad = ol.angleRad;
                    ov.m11 = ol.m11;
                    ov.m12 = ol.m12;
                    ov.m21 = ol.m21;
                    ov.m22 = ol.m22;
                    ov.useAffine = ol.useAffine;
                    ov.showOverflowHud = ol.showOverflowHud;
                    ov.allowEllipseFallback = false;
                    ov.spriteId = ol.spriteId;
                    ov.vectorGeoId = ol.vectorGeoId;
                    if (surface->SetBrushOutline(ov)) {
                        BrushLabOutlineBus::RecordGpuOutlineFrame();
                        const HRESULT hr = surface->Present();
                        if (FAILED(hr)) {
                            detach();
                        }
                    }
                }
            } else {
                // Immediately hide outline when cursor leaves canvas, hovers a palette, or holds modifiers.
                waitMs = 16;
                if (surface && surface->HasBrushOutline()) {
                    surface->ClearBrushOutline();
                    if (FAILED(surface->Present())) detach();
                }
            }
        } else if (surface) {
            if (activeCanvas && !IsWindow(activeCanvas)) {
                detach();
            } else if (surface->HasBrushOutline()) {
                surface->ClearBrushOutline();
                if (FAILED(surface->Present())) detach();
            }
        }

        WaitForSingleObject(st.wakeEvent, waitMs);
    }

    detach();
    return 0;
}

uint64_t Counter() noexcept {
    LARGE_INTEGER q{};
    QueryPerformanceCounter(&q);
    return uint64_t(q.QuadPart);
}

uint64_t Frequency() noexcept {
    LARGE_INTEGER f{};
    return (QueryPerformanceFrequency(&f) && f.QuadPart > 0) ? uint64_t(f.QuadPart) : 10000000ULL;
}

bool SamePoint(POINT a, POINT b) noexcept {
    return a.x == b.x && a.y == b.y;
}

bool PredictiveStrokeEnabledBySentinel() noexcept {
    wchar_t localApp[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, MAX_PATH);
    if (!n || n >= MAX_PATH - 48) return false;
    wchar_t path[MAX_PATH]{};
    swprintf_s(path, L"%s\\CSPPlus\\ENABLE_PREDICTIVE_STROKE", localApp);
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

std::atomic<bool> gGlobalPredictiveCapExplicit{false};
std::atomic<bool> gGlobalPredictiveCapEnabled{false};

Point MakeCanvasPoint(uint64_t sequence, LONG screenX, LONG screenY, POINT origin,
                      uint16_t pressure = 0, uint8_t flags = 0) noexcept {
    const int64_t cx = std::clamp<int64_t>(int64_t(screenX) - origin.x, -32768, 32767);
    const int64_t cy = std::clamp<int64_t>(int64_t(screenY) - origin.y, -32768, 32767);
    return Point{sequence, static_cast<int32_t>(cx), static_cast<int32_t>(cy), pressure, flags};
}

} // namespace

void SetGlobalPredictiveCapEnabled(bool on) noexcept {
    gGlobalPredictiveCapEnabled.store(on, std::memory_order_release);
    gGlobalPredictiveCapExplicit.store(true, std::memory_order_release);
}

bool GlobalPredictiveCapEnabled() noexcept {
    if (gGlobalPredictiveCapExplicit.load(std::memory_order_acquire)) {
        return gGlobalPredictiveCapEnabled.load(std::memory_order_acquire);
    }
    return PredictiveStrokeEnabledBySentinel();
}

bool LiveCanvasGuide::ViewCurrent() const noexcept {
    if (!activeCanvas_ || !root_ || !IsWindow(activeCanvas_) || !IsWindowVisible(activeCanvas_) ||
        !IsWindowEnabled(activeCanvas_)) {
        return false;
    }
    DWORD pid = 0;
    RECT client{};
    POINT origin{};
    if (GetWindowThreadProcessId(activeCanvas_, &pid) != owner_ || pid != GetCurrentProcessId() ||
        GetAncestor(activeCanvas_, GA_ROOT) != root_) {
        return false;
    }
    if (!GetClientRect(activeCanvas_, &client) || !EqualRect(&client, &client_) ||
        !ClientToScreen(activeCanvas_, &origin) || !SamePoint(origin, origin_)) {
        return false;
    }
    if (!persistent_ && archive_) {
        RECT canvas{}, rootRect{};
        if (!GetWindowRect(archive_->canvas, &canvas) || !EqualRect(&canvas, &archive_->canvasRect) ||
            !GetWindowRect(archive_->root, &rootRect) || !EqualRect(&rootRect, &archive_->rootRect)) {
            return false;
        }
    }
    return true;
}

bool LiveCanvasGuide::EnsureSurfaceForCanvas(HWND canvas) noexcept {
    if (!canvas || !root_ || !IsWindow(canvas) || !IsWindowVisible(canvas) || !IsWindowEnabled(canvas)) {
        return false;
    }
    if (surface_ && activeCanvas_ == canvas && ViewCurrent()) {
        return true;
    }
    DetachSurface("rebind_canvas");
    DWORD pid = 0;
    wchar_t cls[128]{};
    if (GetWindowThreadProcessId(canvas, &pid) != owner_ || pid != GetCurrentProcessId() ||
        GetAncestor(canvas, GA_ROOT) != root_ || !GetClassNameW(canvas, cls, 128) ||
        !BrushLabInput::IsCanvasWindowMatch(canvas, root_, cls)) {
        return false;
    }
    RECT client{};
    POINT origin{};
    if (!GetClientRect(canvas, &client) || IsRectEmpty(&client) || !ClientToScreen(canvas, &origin)) {
        return false;
    }
    try {
        const StrokeKey viewKey{
            reinterpret_cast<uintptr_t>(root_),
            sdkObservation_ ? sdkObservation_ : session_,
            session_,
            0
        };
        surface_ = std::make_unique<CanvasSurface>(canvas, client, viewKey);
        activeCanvas_ = canvas;
        client_ = client;
        origin_ = origin;
        const UINT dpi = GetDpiForWindow(canvas);
        canvasDpi_ = dpi ? dpi : 96u;
        strokeId_ = 0;
        placement_ = surface_->TargetPlacement();
        backendName_ = surface_->BackendName();
        BrushLabOutlineBus::SetConsumerCanvas(canvas);
        return true;
    } catch (const DisplayFailure& f) {
        error_ = f.code;
        outcome_ = "surface_unavailable";
        surface_.reset();
        activeCanvas_ = nullptr;
        return false;
    } catch (...) {
        error_ = E_OUTOFMEMORY;
        outcome_ = "surface_unavailable";
        surface_.reset();
        activeCanvas_ = nullptr;
        return false;
    }
}

void LiveCanvasGuide::ResetActiveStrokeBuffers() noexcept {
    started_ = false;
    released_ = false;
    strokeVisible_ = false;
    strokeEverShown_ = false;
    activeStrokeFlags_ = 0;
    first_ = 0;
    last_ = 0;
    releaseObservedQpc_ = 0;
    presentedSeq_ = 0;
    pointQpcs_.clear();
    strokePoints_.clear();
    pointArcPx_.clear();
}

CatchupVisibilityInput LiveCanvasGuide::ComputeVisibilityInput(
    uint64_t nowQpc, const ConsumeProgress::Snapshot& ack) const noexcept {
    CatchupVisibilityInput in{};
    in.currentlyVisible = strokeVisible_;
    const size_t total = strokePoints_.size();
    if (!started_ || total == 0 || presentedSeq_ >= total || pointQpcs_.size() != total) {
        return in;
    }
    uint64_t effectiveSeq = presentedSeq_;
    // While the guide is still hidden, evaluate real input catchup pressure against CSP's
    // consumed progress (ack.committedQpc) rather than letting the 100ms VRAM display-pace
    // flush backstop hold effectiveSeq at 0 and falsely trip the 75ms burst visibility gate
    // on smooth zero-lag pen/mouse strokes. Once visible, stay VRAM-gated (presentedSeq_) so
    // the guide never hides before dirty VRAM tiles actually flush to screen.
    if (!strokeVisible_ && first_ != 0 && ack.downQpc == first_ && ack.committedQpc >= first_) {
        uint64_t consumedSeq = effectiveSeq;
        while (consumedSeq < total && pointQpcs_[size_t(consumedSeq)] <= ack.committedQpc) {
            ++consumedSeq;
        }
        if (consumedSeq > effectiveSeq) effectiveSeq = consumedSeq;
    }
    if (effectiveSeq >= total) {
        return in;
    }
    const size_t firstPendingIdx = static_cast<size_t>(effectiveSeq);
    const size_t anchorIdx = (effectiveSeq > 0) ? static_cast<size_t>(effectiveSeq - 1) : 0;
    in.pendingPoints = total - firstPendingIdx;
    const uint64_t oldestQpc = pointQpcs_[firstPendingIdx];
    const uint64_t refQpc = (nowQpc >= pointQpcs_.back()) ? nowQpc : pointQpcs_.back();
    if (qpcFreq_ && refQpc > oldestQpc) {
        in.oldestPendingAgeMs = static_cast<double>(refQpc - oldestQpc) * 1000.0 / static_cast<double>(qpcFreq_);
    }
    if (pointArcPx_.size() == total) {
        const float arcPx = (std::max)(0.0f, pointArcPx_.back() - pointArcPx_[anchorIdx]);
        const float dpi = static_cast<float>(canvasDpi_ ? canvasDpi_ : 96u);
        in.pendingArcDip = arcPx * 96.0f / dpi;
    }
    return in;
}

bool LiveCanvasGuide::MaterializeStrokeOnSurface() noexcept {
    if (!surface_ || !started_ || strokePoints_.empty() || presentedSeq_ >= strokePoints_.size()) {
        return false;
    }
    surface_->CancelAll();
    ++strokeId_;
    key_ = {reinterpret_cast<uintptr_t>(root_), sdkObservation_, session_, strokeId_};
    const size_t total = strokePoints_.size();
    const size_t anchorIdx = (presentedSeq_ > 0) ? static_cast<size_t>(presentedSeq_ - 1) : 0;
    if (!surface_->Begin(key_, strokePoints_[anchorIdx], SelectGuideInkWithProxy(activeStrokeFlags_, activeBrushDiameterPx_))) {
        return false;
    }
    if (presentedSeq_ > 0) {
        if (!surface_->NativePresentedThrough(key_, presentedSeq_)) {
            surface_->CancelAll();
            return false;
        }
    }
    const size_t startIdx = (presentedSeq_ > 0) ? static_cast<size_t>(presentedSeq_) : 1;
    for (size_t i = startIdx; i < total; ++i) {
        const bool isFinalRelease = (i + 1 == total) && released_;
        const bool ok = isFinalRelease
            ? surface_->Release(key_, strokePoints_[i])
            : surface_->Move(key_, strokePoints_[i]);
        if (!ok) {
            surface_->CancelAll();
            return false;
        }
    }
    strokeVisible_ = true;
    if (!strokeEverShown_) {
        strokeEverShown_ = true;
        ++strokesShown_;
    }
    return true;
}

bool LiveCanvasGuide::HideStrokeOnSurface(bool presentNow) noexcept {
    if (!strokeVisible_) return false;
    strokeVisible_ = false;
    if (surface_) {
        surface_->Cancel(key_);
        surface_->CancelAll();
        if (presentNow) {
            const HRESULT hr = surface_->Present();
            if (FAILED(hr)) {
                DetachSurface("hide_present_failed", hr);
                return false;
            }
        }
    }
    return true;
}

void LiveCanvasGuide::CancelActiveStroke(const char* why, bool presentNow, bool forcePresent) noexcept {
    const bool hadVisibleSurface = surface_ && surface_->HasActiveStrokes();
    const bool hadStroke = started_ || hadVisibleSurface;
    if (surface_) {
        if (strokeVisible_) {
            surface_->Cancel(key_);
        }
        surface_->CancelAll();
        if (presentNow && (hadVisibleSurface || forcePresent)) {
            const HRESULT hr = surface_->Present();
            if (FAILED(hr)) {
                DetachSurface("cancel_present_failed", hr);
            }
        }
    }
    ResetActiveStrokeBuffers();
    if (hadStroke) {
        ++abortsCleared_;
        outcome_ = why;
    }
}

void LiveCanvasGuide::DetachSurface(const char* why, HRESULT code) noexcept {
    BrushLabOutlineBus::SetConsumerCanvas(nullptr);
    if (started_) ++abortsCleared_;
    surface_.reset();
    activeCanvas_ = nullptr;
    client_ = {};
    origin_ = {};
    canvasDpi_ = 96u;
    strokeId_ = 0;
    ResetActiveStrokeBuffers();
    if (why) outcome_ = why;
    if (FAILED(code)) error_ = code;
}

void LiveCanvasGuide::End(const char* why, HRESULT code) noexcept {
    DetachSurface(why, code);
    armed_ = false;
}

void LiveCanvasGuide::Arm(const BrushLabInput::CanvasMouseArchive& archive, Observation sdk, uint64_t session) noexcept {
    if (!archive.Open() || !archive.points || !session) return;
    persistent_ = false;
    lagGateEnabled_ = false;
    archive_ = &archive;
    feed_ = nullptr;
    root_ = archive.root;
    panel_ = archive.panel;
    owner_ = archive.owner;
    session_ = session;
    sdkObservation_ = sdk.ordinal ? sdk.ordinal : session;
    qpcFreq_ = archive.frequency ? archive.frequency : Frequency();
    consumed_ = 0;
    const HWND fg = GetForegroundWindow();
    if (!BrushLabInput::ForegroundBelongsToRoot(fg, root_, true) && fg != panel_) {
        End("scope_unavailable");
        return;
    }
    if (!EnsureSurfaceForCanvas(archive.canvas)) {
        End("surface_unavailable", error_);
        return;
    }
    if (!archive.Open()) {
        End("context_ended");
        return;
    }
    armed_ = true;
    outcome_ = "armed";
}

void LiveCanvasGuide::ArmPersistent(GuideFeed& feed, HWND root, HWND panel, DWORD owner,
                                    uint64_t session, uint64_t qpcFreq, GuideFeed* penFeed) noexcept {
    if (!root || !owner || !session) return;
    persistent_ = true;
    lagGateEnabled_ = true;
    archive_ = nullptr;
    feed_ = &feed;
    penFeed_ = penFeed;
    root_ = root;
    panel_ = panel;
    owner_ = owner;
    session_ = session;
    sdkObservation_ = session;
    qpcFreq_ = qpcFreq ? qpcFreq : Frequency();
    lastFeedAbortGen_ = feed.AbortGeneration();
    lastFeedOverflow_ = feed.OverflowCount();
    lastPenFeedAbortGen_ = penFeed ? penFeed->AbortGeneration() : 0;
    lastPenFeedOverflow_ = penFeed ? penFeed->OverflowCount() : 0;
    lastProgressAbortGen_ = 0;
    suppressedDownQpc_ = 0;
    armed_ = true;
    outcome_ = "armed_persistent";
    if (!predictiveCapExplicit_) {
        predictiveCapCfg_.enabled = GlobalPredictiveCapEnabled();
    }
    PauseStandaloneOutlineForGuide();
    BrushLabOutlineBus::SetConsumerEnabled(true);
}

bool LiveCanvasGuide::PopNextPersistentEvent(GuideEvent& out) noexcept {
    GuideEvent m{};
    GuideEvent p{};
    const bool hasM = feed_ && feed_->Peek(m);
    const bool hasP = penFeed_ && penFeed_->Peek(p);
    if (!hasM && !hasP) return false;
    if (hasM && (!hasP || m.qpc <= p.qpc)) {
        return feed_->Pop(out);
    }
    return penFeed_->Pop(out);
}

void LiveCanvasGuide::ProcessArchive(const ConsumeProgress& progress, bool vramDirty,
                                     uint64_t vramLastFlushQpc, bool assumeForeground) {
    const auto& a = *archive_;
    const auto snap = progress.Read();
    if (snap.abortGen != lastProgressAbortGen_) {
        lastProgressAbortGen_ = snap.abortGen;
        CancelActiveStroke("interrupted");
        End("interrupted");
        return;
    }
    const size_t n = a.count.load(std::memory_order_acquire);
    if (!n && !started_) return;
    if (!ViewCurrent() || (!assumeForeground && !BrushLabInput::ForegroundBelongsToRoot(GetForegroundWindow(), root_, true))) {
        End("view_changed");
        return;
    }
    if (n > DisplayLimit || n > a.capacity) {
        End("display_limit");
        return;
    }
    bool changed = false;
    for (; consumed_ < n; ++consumed_) {
        const auto& raw = a.points[consumed_];
        const Point point = MakeCanvasPoint(uint64_t(consumed_) + 1, raw.x, raw.y, origin_);
        bool ok = false;
        if (raw.message == WM_LBUTTONDOWN && !started_ && !consumed_) {
            ++strokeId_;
            key_ = {reinterpret_cast<uintptr_t>(root_), sdkObservation_, session_, strokeId_};
            ok = surface_->Begin(key_, point, DualColorGuideInk);
            if (ok) {
                started_ = true;
                first_ = raw.qpc;
                pointQpcs_.clear();
                pointQpcs_.push_back(raw.qpc);
                presentedSeq_ = 0;
            }
        } else if (raw.message == WM_MOUSEMOVE && started_ && !released_) {
            ok = surface_->Move(key_, point);
            if (ok) pointQpcs_.push_back(raw.qpc);
        } else if (raw.message == WM_LBUTTONUP && started_ && !released_) {
            ok = surface_->Release(key_, point);
            if (ok) {
                pointQpcs_.push_back(raw.qpc);
                released_ = true;
                last_ = raw.qpc;
                releaseObservedQpc_ = Counter();
            }
        }
        if (!ok) {
            End("gesture_changed");
            return;
        }
        ++drawnPoints_;
        changed = true;
    }

    if (started_) {
        const auto freshSnap = progress.Read();
        const auto dec = ComputeRetract(pointQpcs_, presentedSeq_, first_, last_, released_,
                                        freshSnap, vramDirty, vramLastFlushQpc);
        if (dec.targetSequence > presentedSeq_) {
            if (surface_->NativePresentedThrough(key_, dec.targetSequence)) {
                presentedSeq_ = dec.targetSequence;
                ++progressiveTrims_;
                changed = true;
            }
        }
        if (dec.completeStroke) {
            const HRESULT hr = surface_->Present();
            if (FAILED(hr)) {
                End("handoff_failed", hr);
                return;
            }
            handoff_ = Counter();
            ++strokesCompleted_;
            End("internal_ack_handoff");
            return;
        }
        if (released_) {
            const uint64_t nowQpc = Counter();
            if (qpcFreq_ && nowQpc >= releaseObservedQpc_ && (nowQpc - releaseObservedQpc_) >= qpcFreq_ * 15) {
                End("handoff_timeout");
                return;
            }
        }
    }

    if (changed) {
        const HRESULT hr = surface_->Present();
        if (FAILED(hr)) {
            End("present_failed", hr);
            return;
        }
        const auto now = Counter();
        ++frames_;
        if (!firstFrame_) firstFrame_ = now;
        if (!released_ && pointQpcs_.size() > 1) {
            ++dragFrames_;
            movingFrame_ = now;
        }
        if (released_) releaseFrame_ = now;
    }
}

void LiveCanvasGuide::ProcessPersistent(const ConsumeProgress& progress, bool vramDirty,
                                        uint64_t vramLastFlushQpc, bool assumeForeground) {
    if (!feed_) return;

    const auto snap0 = progress.Read();
    if (snap0.abortUpToQpc > suppressedDownQpc_) suppressedDownQpc_ = snap0.abortUpToQpc;
    const uint64_t feedAbort = feed_->AbortGeneration();
    const uint64_t feedOverflow = feed_->OverflowCount();
    const uint64_t penFeedAbort = penFeed_ ? penFeed_->AbortGeneration() : 0;
    const uint64_t penFeedOverflow = penFeed_ ? penFeed_->OverflowCount() : 0;
    const bool progressAborted = snap0.abortGen != lastProgressAbortGen_;
    const bool mouseFeedAborted = (feedAbort != lastFeedAbortGen_);
    const bool penFeedAborted = (penFeedAbort != lastPenFeedAbortGen_);
    const bool overflowed = (feedOverflow != lastFeedOverflow_) || (penFeedOverflow != lastPenFeedOverflow_);
    lastProgressAbortGen_ = snap0.abortGen;
    lastFeedAbortGen_ = feedAbort;
    lastFeedOverflow_ = feedOverflow;
    lastPenFeedAbortGen_ = penFeedAbort;
    lastPenFeedOverflow_ = penFeedOverflow;

    if (overflowed) {
        feed_->SkipToLatest();
        if (penFeed_) penFeed_->SkipToLatest();
        CancelActiveStroke("feed_overflow");
    } else if (progressAborted ||
               (mouseFeedAborted && (!started_ || (activeStrokeFlags_ & kGuideFlagPen) == 0)) ||
               (penFeedAborted && (!started_ || (activeStrokeFlags_ & kGuideFlagPen) != 0))) {
        CancelActiveStroke("interrupted");
    }

    const HWND fg = GetForegroundWindow();
    const bool fgOk = assumeForeground || BrushLabInput::ForegroundBelongsToRoot(fg, root_, true);
    if (!fgOk) {
        if (started_) CancelActiveStroke("focus_lost");
        // Drain stale points generated before focus left so they don't appear upon return.
        GuideEvent discard{};
        while (feed_->Pop(discard)) {}
        if (penFeed_) {
            while (penFeed_->Pop(discard)) {}
        }
        return;
    }

    if (surface_ && !ViewCurrent()) {
        DetachSurface("view_changed");
    }

    bool changed = false;
    GuideEvent ev{};
    unsigned processed = 0;
    while (processed < 4096 && PopNextPersistentEvent(ev)) {
        ++processed;
        const bool evIsPen = (ev.flags & kGuideFlagPen) != 0;
        const bool activeIsPen = started_ && ((activeStrokeFlags_ & kGuideFlagPen) != 0);
        if (ev.message == WM_LBUTTONDOWN) {
            if (suppressedDownQpc_ && ev.qpc <= suppressedDownQpc_) continue;
            // Never allow a Wintab-synthesized mouse WM_LBUTTONDOWN to hijack an active pen stroke.
            if (activeIsPen && !released_ && !evIsPen) continue;
            if (started_) {
                const bool prevVisible = strokeVisible_;
                if (!prevVisible && !activeIsPen && evIsPen) {
                    // Cleanly supersede an unseen stray pre-pen mouse DOWN without counting an abort.
                    ResetActiveStrokeBuffers();
                } else {
                    CancelActiveStroke("new_stroke", false);
                    if (prevVisible) changed = true;
                }
            }
            if (!EnsureSurfaceForCanvas(ev.canvas)) continue;
            ResetActiveStrokeBuffers();
            const Point p = MakeCanvasPoint(1, ev.x, ev.y, origin_, ev.pressure, ev.flags);
            started_ = true;
            activeStrokeFlags_ = ev.flags;
            first_ = ev.qpc;
            strokePoints_.push_back(p);
            pointQpcs_.push_back(ev.qpc);
            pointArcPx_.push_back(0.0f);
            ++drawnPoints_;
            if (!lagGateEnabled_) {
                if (MaterializeStrokeOnSurface()) {
                    changed = true;
                } else {
                    ResetActiveStrokeBuffers();
                }
            }
        } else if (ev.message == WM_MOUSEMOVE) {
            if (!started_ || released_ || !surface_ || ev.canvas != activeCanvas_ || evIsPen != activeIsPen) continue;
            if (pointQpcs_.size() >= DisplayLimit) {
                CancelActiveStroke("display_limit", true, changed);
                changed = false;
                continue;
            }
            const uint64_t seq = static_cast<uint64_t>(pointQpcs_.size()) + 1;
            const Point p = MakeCanvasPoint(seq, ev.x, ev.y, origin_, ev.pressure, ev.flags);
            const float segLen = strokePoints_.empty()
                ? 0.0f
                : std::hypot(static_cast<float>(p.x - strokePoints_.back().x),
                             static_cast<float>(p.y - strokePoints_.back().y));
            const float nextArc = pointArcPx_.empty() ? segLen : (pointArcPx_.back() + segLen);
            if (strokeVisible_) {
                if (!surface_->Move(key_, p)) continue;
                changed = true;
            }
            strokePoints_.push_back(p);
            pointQpcs_.push_back(ev.qpc);
            pointArcPx_.push_back(nextArc);
            ++drawnPoints_;
        } else if (ev.message == WM_LBUTTONUP) {
            if (!started_ || released_ || !surface_ || ev.canvas != activeCanvas_ || evIsPen != activeIsPen) continue;
            const uint64_t seq = static_cast<uint64_t>(pointQpcs_.size()) + 1;
            const Point p = MakeCanvasPoint(seq, ev.x, ev.y, origin_, ev.pressure, ev.flags);
            const float segLen = strokePoints_.empty()
                ? 0.0f
                : std::hypot(static_cast<float>(p.x - strokePoints_.back().x),
                             static_cast<float>(p.y - strokePoints_.back().y));
            const float nextArc = pointArcPx_.empty() ? segLen : (pointArcPx_.back() + segLen);
            if (strokeVisible_) {
                if (!surface_->Release(key_, p)) {
                    CancelActiveStroke("release_rejected", true, changed);
                    changed = false;
                    continue;
                }
                changed = true;
            }
            strokePoints_.push_back(p);
            pointQpcs_.push_back(ev.qpc);
            pointArcPx_.push_back(nextArc);
            released_ = true;
            last_ = ev.qpc;
            releaseObservedQpc_ = Counter();
            ++drawnPoints_;
        }
    }

    if (started_ && surface_) {
        const auto freshSnap = progress.Read();
        if (freshSnap.abortGen != lastProgressAbortGen_) {
            lastProgressAbortGen_ = freshSnap.abortGen;
            CancelActiveStroke("interrupted", true, changed);
            return;
        }
        const auto dec = ComputeRetract(pointQpcs_, presentedSeq_, first_, last_, released_,
                                        freshSnap, vramDirty, vramLastFlushQpc);
        if (dec.targetSequence > presentedSeq_) {
            if (strokeVisible_) {
                if (surface_->NativePresentedThrough(key_, dec.targetSequence)) {
                    presentedSeq_ = dec.targetSequence;
                    ++progressiveTrims_;
                    changed = true;
                }
            } else {
                presentedSeq_ = dec.targetSequence;
                ++progressiveTrims_;
            }
        }
        if (dec.completeStroke) {
            const bool wasVisible = strokeVisible_;
            const bool everShown = strokeEverShown_;
            const uint8_t completedFlags = activeStrokeFlags_;
            if (wasVisible) {
                if (surface_->HasActiveStrokes()) {
                    surface_->CancelAll();
                }
                changed = true;
            }
            ResetActiveStrokeBuffers();
            ++strokesCompleted_;
            if (!everShown) ++strokesSuppressedLowLag_;
            if ((completedFlags & kGuideFlagPen) != 0) ++penStrokesCompleted_;
            if ((completedFlags & kGuideFlagEraser) != 0) ++eraserStrokesCompleted_;
            handoff_ = Counter();
            outcome_ = "internal_ack_handoff";
        } else {
            if (released_) {
                const uint64_t nowQpc = Counter();
                const uint64_t elapsed = nowQpc >= releaseObservedQpc_ ? (nowQpc - releaseObservedQpc_) : 0;
                // If MouseBridge did not bind this stroke (e.g., passed directly to native), clear
                // after 150 ms so zero residual guide lines can ever remain on canvas.
                if (freshSnap.downQpc != first_ && qpcFreq_ && elapsed >= (qpcFreq_ * 150 / 1000)) {
                    CancelActiveStroke("unbound_cleared", true, changed);
                    return;
                }
                if (qpcFreq_ && elapsed >= (qpcFreq_ * 15)) {
                    CancelActiveStroke("handoff_timeout", true, changed);
                    return;
                }
            }
            if (lagGateEnabled_) {
                const auto effPolicy = EffectiveVisibilityPolicy(visibilityPolicy_, activeBrushDiameterPx_);
                const bool wantVisible = EvaluateCatchupVisibility(
                    ComputeVisibilityInput(Counter(), freshSnap), effPolicy);
                if (wantVisible && !strokeVisible_) {
                    if (MaterializeStrokeOnSurface()) changed = true;
                } else if (!wantVisible && strokeVisible_) {
                    if (HideStrokeOnSurface(false)) changed = true;
                }
            }
        }
    }

    // Phase 16A (Opt-In, Default OFF): Bounded 1-frame kinematic prediction cap.
    // Auto-retracts/clears immediately on release, pause (>32 ms), cancel, or stroke completion.
    if (surface_) {
        bool capSet = false;
        const bool predActive = predictiveCapExplicit_
            ? predictiveCapCfg_.enabled
            : (gGlobalPredictiveCapExplicit.load(std::memory_order_acquire)
                   ? gGlobalPredictiveCapEnabled.load(std::memory_order_acquire)
                   : predictiveCapCfg_.enabled);
        if (predActive && started_ && !released_ &&
            strokePoints_.size() >= 3u && pointQpcs_.size() == strokePoints_.size() && qpcFreq_ > 0u) {
            auto effPredCfg = predictiveCapCfg_;
            effPredCfg.enabled = true;
            const size_t nPts = strokePoints_.size();
            const uint64_t nowQpc = Counter();
            const uint64_t lastQpc = pointQpcs_[nPts - 1u];
            const uint64_t staleMax = qpcFreq_ * 32u / 1000u;
            if (nowQpc >= lastQpc && (nowQpc - lastQpc) <= staleMax) {
                const double invFreq = 1.0 / static_cast<double>(qpcFreq_);
                const auto& p0 = strokePoints_[nPts - 3u];
                const auto& p1 = strokePoints_[nPts - 2u];
                const auto& p2 = strokePoints_[nPts - 1u];
                const double t0 = static_cast<double>(pointQpcs_[nPts - 3u] - first_) * invFreq;
                const double t1 = static_cast<double>(pointQpcs_[nPts - 2u] - first_) * invFreq;
                const double t2 = static_cast<double>(lastQpc - first_) * invFreq;
                const auto pred = BrushLabInputDsp::ComputeKinematicPrediction(
                    double(p0.x), double(p0.y), t0,
                    double(p1.x), double(p1.y), t1,
                    double(p2.x), double(p2.y), t2, effPredCfg);
                if (pred.valid) {
                    PredictiveCapOverlay cap{};
                    cap.visible = true;
                    cap.anchor = p2;
                    cap.predicted = p2;
                    cap.predicted.sequence = p2.sequence + 1u;
                    cap.predicted.x = static_cast<int32_t>(std::clamp(std::llround(pred.predX), 0LL, static_cast<long long>(client_.right)));
                    cap.predicted.y = static_cast<int32_t>(std::clamp(std::llround(pred.predY), 0LL, static_cast<long long>(client_.bottom)));
                    cap.appearance = SelectGuideInkWithProxy(activeStrokeFlags_, activeBrushDiameterPx_);
                    if (surface_->SetPredictiveCap(cap)) {
                        changed = true;
                        ++predictiveCapsRendered_;
                    }
                    capSet = true;
                }
            }
        }
        if (!capSet && surface_->HasPredictiveCap()) {
            surface_->ClearPredictiveCap();
            changed = true;
        }
    }

    // Phase 9B + 18: Unlimited-zoom (>2500px..262144px) DirectComposition GPU vector brush outline overlay sync.
    {
        const auto ol = BrushLabOutlineBus::ReadOutline();
        const bool hasGeometry = (ol.vectorGeoId != 0u || ol.spriteId != 0u);
        if (ol.visible && ol.canvas != nullptr && ol.radiusX >= 0.5f && ol.radiusY >= 0.5f &&
            (hasGeometry || assumeForeground)) {
            POINT curPt{};
            RECT cr{};
            const bool onCanvas = assumeForeground
                ? true
                : IsCursorOnUnoccludedCanvas(ol.canvas, curPt, cr);
            if (onCanvas) {
                if (!surface_ || activeCanvas_ != ol.canvas) {
                    if (EnsureSurfaceForCanvas(ol.canvas)) {
                        changed = true;
                    }
                }
                if (surface_ && activeCanvas_ == ol.canvas) {
                    const float cx = (!assumeForeground) ? float(curPt.x) : ol.centerX;
                    const float cy = (!assumeForeground) ? float(curPt.y) : ol.centerY;
                    BrushOutlineOverlay ov{};
                    ov.visible = true;
                    ov.centerX = cx;
                    ov.centerY = cy;
                    ov.radiusX = ol.radiusX;
                    ov.radiusY = ol.radiusY;
                    ov.angleRad = ol.angleRad;
                    ov.m11 = ol.m11;
                    ov.m12 = ol.m12;
                    ov.m21 = ol.m21;
                    ov.m22 = ol.m22;
                    ov.useAffine = ol.useAffine;
                    ov.showOverflowHud = ol.showOverflowHud;
                    ov.allowEllipseFallback = false;
                    ov.spriteId = ol.spriteId;
                    ov.vectorGeoId = ol.vectorGeoId;
                    if (surface_->SetBrushOutline(ov)) {
                        changed = true;
                        BrushLabOutlineBus::RecordGpuOutlineFrame();
                    }
                }
            } else if (surface_ && surface_->HasBrushOutline()) {
                surface_->ClearBrushOutline();
                changed = true;
            }
        } else if (surface_ && surface_->HasBrushOutline()) {
            surface_->ClearBrushOutline();
            changed = true;
        }
    }

    if (changed && surface_) {
        const HRESULT hr = surface_->Present();
        if (FAILED(hr)) {
            DetachSurface("present_failed", hr);
            return;
        }
        if (hr == S_OK) {
            const auto now = Counter();
            ++frames_;
            if (!firstFrame_) firstFrame_ = now;
            if (strokeVisible_ && !released_ && pointQpcs_.size() > 1) {
                ++dragFrames_;
                movingFrame_ = now;
            }
            if (strokeVisible_ && released_) releaseFrame_ = now;
        }
    }
}

void LiveCanvasGuide::Tick(const ConsumeProgress& progress, bool enabled, bool fenced,
                           bool vramDirty, uint64_t vramLastFlushQpc, bool assumeForeground,
                           unsigned screenBrushDiameterPx) noexcept {
    if (!armed_) {
        if (!StandaloneState().running.load(std::memory_order_acquire)) {
            BrushLabOutlineBus::SetConsumerEnabled(false);
        }
        return;
    }
    if (!enabled || fenced) {
        End("context_ended");
        ResumeStandaloneOutlineAfterGuide();
        return;
    }
    BrushLabOutlineBus::SetConsumerEnabled(true);
    if (!persistent_ && (!archive_ || !archive_->Open())) {
        End("context_ended");
        return;
    }
    activeBrushDiameterPx_ = screenBrushDiameterPx;
    try {
        if (persistent_) ProcessPersistent(progress, vramDirty, vramLastFlushQpc, assumeForeground);
        else ProcessArchive(progress, vramDirty, vramLastFlushQpc, assumeForeground);
    } catch (...) {
        if (persistent_) DetachSurface("display_failed", E_FAIL);
        else End("display_failed", E_FAIL);
    }
}

void LiveCanvasGuide::Finish(const wchar_t* directory) noexcept {
    if (reportWritten_) {
        ResumeStandaloneOutlineAfterGuide();
        return;
    }
    reportWritten_ = true;
    if (armed_) {
        if (started_) CancelActiveStroke("session_ended");
        End(strokesCompleted_ ? outcome_ : "session_ended");
    }
    ResumeStandaloneOutlineAfterGuide();
    if ((!archive_ && !feed_) || !directory || !*directory) return;
    wchar_t path[1600]{};
    if (swprintf_s(path, L"%s\\canvas-guide.json", directory) < 0) return;
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"wb") || !f) return;
    fprintf(f,
        "{\"schema\":2,\"mode\":\"internal_ack_dual_color\",\"backend\":\"%s\",\"persistent\":%s,\"outcome\":\"%s\","
        "\"hresult\":%ld,\"placement\":%u,\"session\":%llu,\"sdk_observation\":%llu,"
        "\"source_points\":%llu,\"frames\":%llu,\"moving_frames\":%llu,"
        "\"strokes_completed\":%llu,\"pen_strokes_completed\":%llu,\"eraser_strokes_completed\":%llu,"
        "\"strokes_shown\":%llu,\"strokes_suppressed_low_lag\":%llu,"
        "\"progressive_trims\":%llu,\"aborts_cleared\":%llu,"
        "\"first_frame_qpc\":%llu,\"last_drag_frame_qpc\":%llu,\"released_frame_qpc\":%llu,"
        "\"native_handoff_qpc\":%llu,\"probe_attempts\":0,\"screen_reads\":0,\"document_writes\":0}\n",
        backendName_, persistent_ ? "true" : "false", outcome_, long(error_), unsigned(placement_),
        session_, sdkObservation_, drawnPoints_, frames_, dragFrames_,
        strokesCompleted_, penStrokesCompleted_, eraserStrokesCompleted_,
        strokesShown_, strokesSuppressedLowLag_,
        progressiveTrims_, abortsCleared_,
        firstFrame_, movingFrame_, releaseFrame_, handoff_);
    fclose(f);
}

bool StartStandaloneOutlineConsumer() noexcept {
    if (GpuOutlineDisabledBySentinel()) return false;
    auto& st = StandaloneState();
    std::lock_guard<std::mutex> lk(st.mu);
    if (st.running.load(std::memory_order_acquire)) {
        if (!st.pausedForGuide.load(std::memory_order_acquire)) {
            BrushLabOutlineBus::SetConsumerEnabled(true);
        }
        return true;
    }
    if (!st.wakeEvent) {
        st.wakeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!st.wakeEvent) return false;
    }
    if (!st.detachedEvent) {
        st.detachedEvent = CreateEventW(nullptr, TRUE, TRUE, nullptr);
        if (!st.detachedEvent) return false;
    }
    st.stopRequested.store(false, std::memory_order_release);
    st.running.store(true, std::memory_order_release);
    BrushLabOutlineBus::SetWakeCallback(&WakeStandaloneOutline);
    st.thread = CreateThread(nullptr, 0, &StandaloneOutlineWorker, nullptr, 0, nullptr);
    if (!st.thread) {
        st.running.store(false, std::memory_order_release);
        BrushLabOutlineBus::SetWakeCallback(nullptr);
        return false;
    }
    if (!st.pausedForGuide.load(std::memory_order_acquire)) {
        BrushLabOutlineBus::SetConsumerEnabled(true);
    }
    return true;
}

void StopStandaloneOutlineConsumer() noexcept {
    auto& st = StandaloneState();
    HANDLE th = nullptr;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        if (!st.running.load(std::memory_order_acquire)) return;
        st.stopRequested.store(true, std::memory_order_release);
        st.running.store(false, std::memory_order_release);
        BrushLabOutlineBus::SetWakeCallback(nullptr);
        BrushLabOutlineBus::ClearOutline();
        if (!st.pausedForGuide.load(std::memory_order_acquire)) {
            BrushLabOutlineBus::SetConsumerEnabled(false);
        }
        WakeStandaloneOutline();
        th = st.thread;
        st.thread = nullptr;
    }
    if (th) {
        WaitForSingleObject(th, 500);
        CloseHandle(th);
    }
}

bool IsStandaloneOutlineConsumerRunning() noexcept {
    return StandaloneState().running.load(std::memory_order_acquire);
}

bool IsPointOnUnoccludedCanvasForTests(HWND canvas, POINT screenPt) noexcept {
    POINT clientPt{};
    RECT cr{};
    return IsPointOnUnoccludedCanvasCore(canvas, screenPt, clientPt, cr);
}

} // namespace BrushLabGuide
