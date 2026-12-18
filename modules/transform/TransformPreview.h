#pragma once
#include <cstdint>
#include <cstddef>

// Interactive preview scheduling for transform operations. Native transform math,
// final rendering, cancellation and document history remain owned by the host.
namespace TransformPreview {
void Init();
bool Available();
bool IsEnabled();
void Enable();
// Also clears only the frame pump's gesture identity/cadence; diagnostic
// lifetime counters and an in-flight native dispatch guard remain intact.
void Disable();
// True only inside a synchronous native move callback. The existing canvas
// hook owns request changes; diagnostics retain identities, never objects.
bool IsUpdating();
// Includes the disabled path so logs can compare the same native work.
bool IsObservingUpdate();
// Includes disabled A/B groups; a behavior-changing caller must also require
// IsEnabled(). The group ends only at the corresponding outer release.
bool IsObservingGroup();
void RecordCanvasRequest(bool shortened, bool knownDuration);
void RecordCanvasRequest(uintptr_t view, bool shortened, bool knownDuration);
// Observation only. The timer event is not decoded or retained, so timer calls
// may include other IDs on a known view. Progressive calls are not display FPS.
class ObserveCanvasTimer {
public:
    explicit ObserveCanvasTimer(uintptr_t view);
    ~ObserveCanvasTimer() noexcept;
    ObserveCanvasTimer(const ObserveCanvasTimer&) = delete;
    ObserveCanvasTimer& operator=(const ObserveCanvasTimer&) = delete;
private:
    uint64_t generation = 0, start = 0;
    size_t slot = 0;
    int exceptions = 0;
    bool outer = false;
};
class ObserveCanvasProgressive {
public:
    ObserveCanvasProgressive(uintptr_t view, int32_t force);
    ~ObserveCanvasProgressive() noexcept;
    ObserveCanvasProgressive(const ObserveCanvasProgressive&) = delete;
    ObserveCanvasProgressive& operator=(const ObserveCanvasProgressive&) = delete;
private:
    uint64_t generation = 0, start = 0, firstRequest = 0, lastRequest = 0;
    int exceptions = 0;
    bool outer = false, hasRequest = false, activePump = false;
};
} // namespace TransformPreview

namespace CspPlusTransform {
void RegisterWithCore() noexcept;
} // namespace CspPlusTransform
