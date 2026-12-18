#pragma once
#include <cstdint>
#include <cstddef>

// Adjustment-layer progressive canvas scheduling. Changes only verified 10-ms
// requests made synchronously in supported layer preview callbacks.
namespace LayerCanvasPreview {
void Init();
bool Available();
enum class Feature { None, Hsv, ColorBalance, Levels, ToneCurve };
namespace detail {
struct Session {
    Feature feature = Feature::None;
    Session* previous = nullptr;
    uint32_t parameterDepth = 0, timerDepth = 0;
    uintptr_t views[8]{};
    size_t viewCount = 0;
    uint64_t requests = 0, parameterRequests = 0, shortened = 0, unknownDuration = 0, viewOverflow = 0;
    uint64_t timerCallbacks = 0, progressiveTicks = 0, progressiveCalls = 0, forceCalls = 0, interrupted = 0;
    uint64_t queueBefore = 0, queueAfter = 0, queueUnreadable = 0;
    double millisecondsPerTick = 0, progressiveMs = 0, maxProgressiveMs = 0;
    int64_t result = -1;
};
} // namespace detail

class ModalScope final {
public:
    explicit ModalScope(Feature feature = Feature::Hsv);
    ~ModalScope();
    void Result(int64_t value) { state.result = value; }
    ModalScope(const ModalScope&) = delete;
    ModalScope& operator=(const ModalScope&) = delete;
private:
    detail::Session state;
    bool active = false;
};

class ParameterScope final {
public:
    explicit ParameterScope(bool valueChange);
    ~ParameterScope();
    ParameterScope(const ParameterScope&) = delete;
    ParameterScope& operator=(const ParameterScope&) = delete;
private:
    detail::Session* state = nullptr;
};
} // namespace LayerCanvasPreview

namespace CspPlusColorPreview {
void RegisterWithCore() noexcept;
} // namespace CspPlusColorPreview
