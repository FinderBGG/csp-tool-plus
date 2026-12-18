#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

// Phase 9C (Direction 9 · 0-RVA):
// Speed-Adaptive 1-Euro (One-Euro) Coordinate Stabilizer + Independent Pressure
// Smoothing / Start-of-Stroke Spike ("Tadpole Head") De-Glitch + PS-Style Stroke Catch-up.
//
// Strictly opt-in (enabled == false by default -> 100% bit-exact pass-through).
// Zero heap allocations, deterministic floating-point math, safe for 60..500 Hz tablets.
namespace BrushLabInputDsp {

struct Config {
    bool enabled = false;
    // 1-Euro XY stabilizer parameters (Casiez et al., CHI 2012):
    //   minCutoffHz: low-speed jitter cutoff (lower = smoother slow lines, e.g. 1.5..6.0 Hz).
    //   beta:        speed responsiveness slope (higher = faster zero-lag snap on quick strokes, e.g. 0.008..0.04).
    //   dCutoffHz:   velocity derivative low-pass cutoff (default 1.0 Hz).
    double minCutoffHz = 2.4;
    double beta = 0.018;
    double dCutoffHz = 1.0;

    // Independent pressure smoothing + initial nib-bounce spike de-glitch:
    //   pressureSmoothMs: low-pass time constant in ms (0 = raw pressure, 6..18 ms = silky).
    //   spikeGuardSamples: number of initial contact samples guarded against single-sample nib spikes.
    //   maxInitialJump: max pressure jump allowed per sample during initial contact guard.
    double pressureSmoothMs = 8.0;
    uint32_t spikeGuardSamples = 3u;
    double maxInitialJump = 0.35;

    // PS-Style Stroke Catch-up on pen lift-off:
    //   When residual lag ||rawUp - filtered|| > catchupThresholdPx, emits 1..maxCatchupSteps
    //   smooth closing points ending at the exact physical lift coordinate.
    bool catchupEnabled = true;
    double catchupThresholdPx = 0.75;
    uint32_t maxCatchupSteps = 4u;

    static Config Preset(uint8_t strength0to100) noexcept {
        Config c{};
        if (strength0to100 == 0u) {
            c.enabled = false;
            return c;
        }
        const double s = std::clamp(double(strength0to100) / 100.0, 0.01, 1.0);
        c.enabled = true;
        // Strength 1..100 maps smoothly from light touch (minCutoff=6.0Hz) to heavy line-art (minCutoff=1.2Hz)
        c.minCutoffHz = 6.0 - 4.8 * s;
        c.beta = 0.032 - 0.020 * s;
        c.dCutoffHz = 1.0;
        c.pressureSmoothMs = 3.0 + 14.0 * s;
        c.spikeGuardSamples = 3u;
        c.maxInitialJump = 0.45 - 0.20 * s;
        c.catchupEnabled = true;
        c.catchupThresholdPx = 0.75;
        c.maxCatchupSteps = 4u;
        return c;
    }
};

struct Sample {
    double x = 0.0;
    double y = 0.0;
    double pressure = 0.0; // normalized [0.0, 1.0]
    double timeSec = 0.0;
};

struct CatchupBatch {
    std::array<Sample, 4> points{};
    uint32_t count = 0;
};

struct FilterStats {
    uint64_t strokesStarted = 0;
    uint64_t samplesFiltered = 0;
    uint64_t pressureSpikesSuppressed = 0;
    uint64_t catchupPointsEmitted = 0;
};

// Phase 16A (Opt-In, Default OFF): Bounded 1-frame kinematic stroke prediction cap.
// Projects 8-12 ms ahead using damped velocity + acceleration with strict spatial leash
// and sharp-corner suppression so fast whips feel zero-latency without corner overshoot.
struct PredictiveCapConfig {
    bool enabled = false;             // Default OFF (0 visual/latency alteration unless opted in)
    double leadTimeMs = 10.0;         // Clamped [4.0, 14.0] ms (~1 frame @ 60-120 Hz)
    double maxLeadPx = 42.0;          // Hard radial cap in client pixels
    double minSpeedPxPerSec = 80.0;   // Suppress prediction during slow detail work
    double accelWeight = 0.35;        // Damped acceleration term [0.0, 0.5]
    double maxTurnCos = 0.55;         // Suppress prediction on sharp turns (cos(theta) < maxTurnCos)
};

struct PredictiveCapResult {
    bool valid = false;
    double predX = 0.0;
    double predY = 0.0;
    double leadPx = 0.0;
};

inline PredictiveCapResult ComputeKinematicPrediction(
    double x0, double y0, double t0Sec,
    double x1, double y1, double t1Sec,
    double x2, double y2, double t2Sec,
    const PredictiveCapConfig& cfg) noexcept {
    PredictiveCapResult out{};
    if (!cfg.enabled) return out;
    if (!std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) || !std::isfinite(y1) ||
        !std::isfinite(x2) || !std::isfinite(y2)) {
        return out;
    }
    const double dt01 = t1Sec - t0Sec;
    const double dt12 = t2Sec - t1Sec;
    if (!std::isfinite(dt01) || !std::isfinite(dt12) ||
        dt01 < 0.0005 || dt01 > 0.050 || dt12 < 0.0005 || dt12 > 0.050) {
        return out;
    }
    const double v01x = (x1 - x0) / dt01;
    const double v01y = (y1 - y0) / dt01;
    const double v12x = (x2 - x1) / dt12;
    const double v12y = (y2 - y1) / dt12;
    const double s01 = std::hypot(v01x, v01y);
    const double s12 = std::hypot(v12x, v12y);
    if (s12 < cfg.minSpeedPxPerSec || s01 < 1e-3) return out;

    const double cosTurn = (v01x * v12x + v01y * v12y) / (s01 * s12);
    if (cosTurn < cfg.maxTurnCos) return out;

    const double leadSec = std::clamp(cfg.leadTimeMs, 4.0, 14.0) * 0.001;
    const double dtAvg = 0.5 * (dt01 + dt12);
    double ax = (v12x - v01x) / dtAvg;
    double ay = (v12y - v01y) / dtAvg;
    const double aMag = std::hypot(ax, ay);
    const double maxAccel = (0.5 * s12) / leadSec;
    if (aMag > maxAccel && aMag > 1e-6) {
        const double sc = maxAccel / aMag;
        ax *= sc;
        ay *= sc;
    }
    const double aW = std::clamp(cfg.accelWeight, 0.0, 0.5);
    double dx = v12x * leadSec + 0.5 * aW * ax * leadSec * leadSec;
    double dy = v12y * leadSec + 0.5 * aW * ay * leadSec * leadSec;
    // Scale down smoothly as turn angle approaches maxTurnCos to avoid sudden pop-in
    const double turnGain = std::clamp((cosTurn - cfg.maxTurnCos) / (1.0 - cfg.maxTurnCos + 1e-6), 0.0, 1.0);
    dx *= turnGain;
    dy *= turnGain;

    double dist = std::hypot(dx, dy);
    const double capPx = (std::max)(2.0, cfg.maxLeadPx);
    if (dist < 1.0) return out;
    if (dist > capPx) {
        const double sc = capPx / dist;
        dx *= sc;
        dy *= sc;
        dist = capPx;
    }
    out.valid = true;
    out.predX = x2 + dx;
    out.predY = y2 + dy;
    out.leadPx = dist;
    return out;
}

class StrokeDspFilter {
    static constexpr double kTwoPi = 6.28318530717958647692;

    struct LowPass {
        bool initialized = false;
        double y = 0.0;
        double s = 0.0;

        void Reset() noexcept {
            initialized = false;
            y = 0.0;
            s = 0.0;
        }

        double Filter(double value, double alpha) noexcept {
            if (!initialized) {
                initialized = true;
                y = value;
                s = value;
                return value;
            }
            const double a = std::clamp(alpha, 0.0, 1.0);
            s = a * value + (1.0 - a) * s;
            y = value;
            return s;
        }
    };

    static double AlphaForCutoff(double cutoffHz, double dtSec) noexcept {
        if (cutoffHz <= 1e-6 || dtSec <= 0.0) return 1.0;
        const double tau = 1.0 / (kTwoPi * cutoffHz);
        return 1.0 / (1.0 + tau / dtSec);
    }

    Config cfg_{};
    bool active_ = false;
    uint32_t contactSampleCount_ = 0;
    double lastTimeSec_ = 0.0;
    double lastFilteredX_ = 0.0;
    double lastFilteredY_ = 0.0;
    double lastFilteredP_ = 0.0;
    std::array<double, 3> initRawP_{};
    LowPass xFilt_{}, dxFilt_{};
    LowPass yFilt_{}, dyFilt_{};
    LowPass pFilt_{};
    FilterStats stats_{};

public:
    void SetConfig(const Config& cfg) noexcept {
        cfg_ = cfg;
        if (!cfg_.enabled) ResetStroke();
    }

    const Config& GetConfig() const noexcept { return cfg_; }
    const FilterStats& Stats() const noexcept { return stats_; }
    void ResetStats() noexcept { stats_ = {}; }
    bool IsStrokeActive() const noexcept { return active_; }

    void ResetStroke() noexcept {
        active_ = false;
        contactSampleCount_ = 0;
        lastTimeSec_ = 0.0;
        lastFilteredX_ = 0.0;
        lastFilteredY_ = 0.0;
        lastFilteredP_ = 0.0;
        initRawP_.fill(0.0);
        xFilt_.Reset();
        dxFilt_.Reset();
        yFilt_.Reset();
        dyFilt_.Reset();
        pFilt_.Reset();
    }

    // Begin a new pen/mouse contact stroke: locks exact starting XY (0 initial offset!)
    // and initializes pressure baseline cleanly.
    Sample OnStrokeDown(double rawX, double rawY, double rawPressure, double timeSec) noexcept {
        ResetStroke();
        const double p = std::clamp(rawPressure, 0.0, 1.0);
        if (!cfg_.enabled) {
            return {rawX, rawY, p, timeSec};
        }
        active_ = true;
        contactSampleCount_ = 1u;
        lastTimeSec_ = timeSec;
        lastFilteredX_ = xFilt_.Filter(rawX, 1.0);
        lastFilteredY_ = yFilt_.Filter(rawY, 1.0);
        dxFilt_.Filter(0.0, 1.0);
        dyFilt_.Filter(0.0, 1.0);
        // Phase 16A: Guard initial 3-packet contact window against anomalous nib-bounce spikes ("tadpole head").
        initRawP_[0] = p;
        double initP = p;
        if (cfg_.spikeGuardSamples > 0u && cfg_.maxInitialJump > 0.0 && cfg_.maxInitialJump < 0.99 &&
            initP > cfg_.maxInitialJump * 2.0) {
            initP = cfg_.maxInitialJump * 2.0;
            ++stats_.pressureSpikesSuppressed;
        }
        lastFilteredP_ = pFilt_.Filter(initP, 1.0);
        ++stats_.strokesStarted;
        ++stats_.samplesFiltered;
        return {lastFilteredX_, lastFilteredY_, lastFilteredP_, timeSec};
    }

    // Filter an in-contact move sample using speed-adaptive 1-Euro XY + smoothed pressure.
    Sample OnStrokeMove(double rawX, double rawY, double rawPressure, double timeSec) noexcept {
        const double p = std::clamp(rawPressure, 0.0, 1.0);
        if (!cfg_.enabled) {
            return {rawX, rawY, p, timeSec};
        }
        if (!active_) {
            return OnStrokeDown(rawX, rawY, p, timeSec);
        }
        double dt = timeSec - lastTimeSec_;
        if (!std::isfinite(dt) || dt < 0.0005) dt = 0.004; // default 250Hz step on duplicate timestamp
        if (dt > 0.080) dt = 0.080;                        // cap long stall pauses cleanly
        lastTimeSec_ = timeSec;
        ++contactSampleCount_;

        // 1-Euro XY filter: compute speed magnitude from filtered derivative so diagonal
        // movement is isotropic (no axis-dependent oval distortion!).
        const double rawDx = (rawX - xFilt_.s) / dt;
        const double rawDy = (rawY - yFilt_.s) / dt;
        const double dAlpha = AlphaForCutoff(cfg_.dCutoffHz, dt);
        const double filtDx = dxFilt_.Filter(rawDx, dAlpha);
        const double filtDy = dyFilt_.Filter(rawDy, dAlpha);
        const double speedPxPerSec = std::hypot(filtDx, filtDy);
        const double cutoff = (std::max)(0.25, cfg_.minCutoffHz + cfg_.beta * speedPxPerSec);
        const double xyAlpha = AlphaForCutoff(cutoff, dt);
        lastFilteredX_ = xFilt_.Filter(rawX, xyAlpha);
        lastFilteredY_ = yFilt_.Filter(rawY, xyAlpha);

        // Independent pressure smoothing + Phase 16A 3-packet median/slew start-of-stroke spike guard
        double targetP = p;
        if (contactSampleCount_ <= 3u) {
            initRawP_[contactSampleCount_ - 1u] = p;
        }
        if (contactSampleCount_ <= cfg_.spikeGuardSamples && cfg_.maxInitialJump > 0.0) {
            if (contactSampleCount_ == 3u) {
                // 3-sample median kills any isolated single-packet nib spike on packet 0, 1, or 2!
                double a = initRawP_[0], b = initRawP_[1], c = initRawP_[2];
                const double med = (std::max)((std::min)(a, b), (std::min)((std::max)(a, b), c));
                if (std::fabs(targetP - med) > cfg_.maxInitialJump) {
                    targetP = med;
                    ++stats_.pressureSpikesSuppressed;
                }
            }
            const double delta = targetP - lastFilteredP_;
            if (delta > cfg_.maxInitialJump) {
                targetP = lastFilteredP_ + cfg_.maxInitialJump;
                ++stats_.pressureSpikesSuppressed;
            }
        }
        if (cfg_.pressureSmoothMs > 0.1) {
            const double tauSec = cfg_.pressureSmoothMs * 0.001;
            const double pAlpha = dt / (tauSec + dt);
            lastFilteredP_ = std::clamp(pFilt_.Filter(targetP, pAlpha), 0.0, 1.0);
        } else {
            lastFilteredP_ = pFilt_.Filter(targetP, 1.0);
        }

        ++stats_.samplesFiltered;
        return {lastFilteredX_, lastFilteredY_, lastFilteredP_, timeSec};
    }

    // Complete stroke on pen lift-off: emits 1..maxCatchupSteps smooth closing samples if
    // filtered XY still lags behind the true physical lift coordinate.
    CatchupBatch OnStrokeUp(double rawX, double rawY, double rawEndPressure, double timeSec) noexcept {
        CatchupBatch out{};
        if (!cfg_.enabled || !active_) {
            ResetStroke();
            return out;
        }
        if (cfg_.catchupEnabled && cfg_.maxCatchupSteps > 0u) {
            const double dx = rawX - lastFilteredX_;
            const double dy = rawY - lastFilteredY_;
            const double dist = std::hypot(dx, dy);
            if (std::isfinite(dist) && dist > cfg_.catchupThresholdPx) {
                const uint32_t maxSteps = (std::min)(uint32_t(out.points.size()), cfg_.maxCatchupSteps);
                const uint32_t steps = std::clamp(
                    static_cast<uint32_t>(std::ceil(dist / 3.0)), 1u, maxSteps);
                const double endP = std::clamp(rawEndPressure, 0.0, 1.0);
                const double baseT = (timeSec >= lastTimeSec_) ? timeSec : lastTimeSec_;
                for (uint32_t i = 0; i < steps; ++i) {
                    const double t = double(i + 1u) / double(steps);
                    // Smoothstep easing for natural tapered closing tail ending at exact (rawX, rawY)
                    const double e = (i + 1u == steps) ? 1.0 : (t * t * (3.0 - 2.0 * t));
                    out.points[i].x = lastFilteredX_ + dx * e;
                    out.points[i].y = lastFilteredY_ + dy * e;
                    out.points[i].pressure = std::clamp(lastFilteredP_ + (endP - lastFilteredP_) * t, 0.0, 1.0);
                    out.points[i].timeSec = baseT + 0.001 * double(i);
                }
                out.count = steps;
                stats_.catchupPointsEmitted += steps;
            }
        }
        ResetStroke();
        return out;
    }
};

// Phase 20B (Opt-In, Default OFF): Krita-Style Speed & Diameter-Adaptive Auto-Spacing Filter.
// Strictly pass-through when enabled == false (0-LSB default untouched).
// When enabled, filters redundant micro-spacing move samples during fast sweeps of large brushes
// (>= 48 px diameter, > 180 px/s), immediately relaxing to 0 spacing on slow detail or sharp corners,
// and NEVER dropping stroke-down or stroke-up endpoints!
struct AutoSpacingConfig {
    bool enabled = false;             // Default OFF
    double diameterFraction = 0.025;  // Max spacing = 2.5% of screen brush diameter at peak speed
    double maxStepPx = 24.0;          // Hard upper cap in client pixels
    double slowSpeedPxPerSec = 180.0; // Below this speed, spacing drops to 0 (detail preserved)
    double fastSpeedPxPerSec = 900.0; // At or above this speed, full spacing applies
    double minTurnCos = 0.65;         // Always emit on sharp turns (cos < 0.65)
};

class AutoSpacingFilter {
    AutoSpacingConfig cfg_{};
    bool active_ = false;
    bool hasDir_ = false;
    double lastEmitX_ = 0.0;
    double lastEmitY_ = 0.0;
    double lastEmitTime_ = 0.0;
    double prevDirX_ = 0.0;
    double prevDirY_ = 0.0;
    uint64_t totalMoves_ = 0;
    uint64_t skippedMoves_ = 0;

public:
    void SetConfig(const AutoSpacingConfig& c) noexcept {
        cfg_ = c;
        if (!cfg_.enabled) ResetStroke();
    }
    const AutoSpacingConfig& GetConfig() const noexcept { return cfg_; }
    void SetEnabled(bool on) noexcept {
        cfg_.enabled = on;
        if (!on) ResetStroke();
    }
    bool Enabled() const noexcept { return cfg_.enabled; }
    uint64_t TotalMoves() const noexcept { return totalMoves_; }
    uint64_t SkippedMoves() const noexcept { return skippedMoves_; }
    void ResetStats() noexcept { totalMoves_ = 0; skippedMoves_ = 0; }

    void ResetStroke() noexcept {
        active_ = false;
        hasDir_ = false;
        lastEmitX_ = 0.0;
        lastEmitY_ = 0.0;
        lastEmitTime_ = 0.0;
        prevDirX_ = 0.0;
        prevDirY_ = 0.0;
    }

    void OnStrokeDown(double x, double y, double timeSec) noexcept {
        active_ = true;
        hasDir_ = false;
        lastEmitX_ = x;
        lastEmitY_ = y;
        lastEmitTime_ = timeSec;
    }

    // Returns true if this contact move sample should be forwarded to host; false to coalesce/skip.
    bool ShouldEmitMove(double x, double y, double timeSec, double brushDiameterPx) noexcept {
        if (!cfg_.enabled) return true;
        ++totalMoves_;
        if (!active_) {
            OnStrokeDown(x, y, timeSec);
            return true;
        }
        const double dx = x - lastEmitX_;
        const double dy = y - lastEmitY_;
        const double dist = std::hypot(dx, dy);
        const double dt = timeSec - lastEmitTime_;
        if (brushDiameterPx < 48.0 || !std::isfinite(dist) || !std::isfinite(dt) || dt <= 1e-5 || dt > 0.050) {
            lastEmitX_ = x; lastEmitY_ = y; lastEmitTime_ = timeSec;
            return true;
        }
        const double speed = dist / dt;
        if (speed <= cfg_.slowSpeedPxPerSec) {
            lastEmitX_ = x; lastEmitY_ = y; lastEmitTime_ = timeSec;
            if (dist > 0.5) { prevDirX_ = dx / dist; prevDirY_ = dy / dist; hasDir_ = true; }
            return true;
        }
        if (hasDir_ && dist > 1.0) {
            const double ux = dx / dist, uy = dy / dist;
            if ((ux * prevDirX_ + uy * prevDirY_) < cfg_.minTurnCos) {
                lastEmitX_ = x; lastEmitY_ = y; lastEmitTime_ = timeSec;
                prevDirX_ = ux; prevDirY_ = uy;
                return true;
            }
        }
        const double t = std::clamp((speed - cfg_.slowSpeedPxPerSec) /
                                    (std::max)(1.0, cfg_.fastSpeedPxPerSec - cfg_.slowSpeedPxPerSec), 0.0, 1.0);
        const double minStep = std::clamp(brushDiameterPx * cfg_.diameterFraction * t, 0.0, cfg_.maxStepPx);
        if (dist < minStep) {
            ++skippedMoves_;
            return false;
        }
        lastEmitX_ = x; lastEmitY_ = y; lastEmitTime_ = timeSec;
        if (dist > 0.5) { prevDirX_ = dx / dist; prevDirY_ = dy / dist; hasDir_ = true; }
        return true;
    }

    void OnStrokeUp() noexcept {
        ResetStroke();
    }
};

} // namespace BrushLabInputDsp
