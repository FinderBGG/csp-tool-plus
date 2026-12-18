#pragma once
#include "InputTrace.h"
#include "MouseBridge.h"
#include "NativeStrokeObserve.h"

namespace BrushLabFirstMouseStart {
// The pre-activation step is exclusively for the first capture of this process.
// A saved/failed old session is deliberately not a substitute for Idle here.
inline bool Quiet(const BrushLabInputTrace::Snapshot& input,
                  const BrushLabMouseBridge::Status& bridge,
                  const BrushLabNativeStroke::Snapshot& native,
                  const BrushLabMouseBridge::ExecutionState& execution) noexcept {
    return input.phase==BrushLabInputTrace::Phase::Idle&&!input.session&&!input.error&&!input.fenced&&
        !input.early&&!input.removed&&!input.dispatched&&!input.penSamples&&!input.overflow&&
        !input.released&&!input.buffered&&!input.sourceJournalOverflow&&
        !input.canvasArchiveActive&&!input.canvasArchiveArmed&&!input.canvasArchiveOpenStroke&&
        !input.canvasArchivePoints&&!input.canvasArchiveStrokes&&
        !bridge.enabled&&!bridge.bound&&!bridge.failed&&!bridge.pendingStop&&!bridge.savePending&&!bridge.saveFailed&&
        !bridge.originalMouse&&!bridge.matched&&!bridge.added&&!bridge.completed&&!bridge.upCompleted&&
        !bridge.confirmedRelease.session&&!bridge.lastStop.sourceSession&&
        !execution.admissionEnabled&&!execution.pendingStop&&!execution.bound&&
        !execution.consumeDepth&&!execution.callbackDepth&&!execution.nativeUpDepth&&
        !native.enabled&&!native.observersInFlight&&!native.inputsInFlight;
}
// Historical Saved counters/fence are retained, not cleared to mimic Idle.
// Actual worker exit and old UI-domain responsibilities are checked by callers.
inline bool SavedQuiet(uint64_t expected,const BrushLabInputTrace::Snapshot& input,
                       const BrushLabMouseBridge::Status& bridge,
                       const BrushLabNativeStroke::Snapshot& native,
                       const BrushLabMouseBridge::ExecutionState& execution) noexcept {
    return expected&&input.session==expected&&input.phase==BrushLabInputTrace::Phase::Saved&&
        !input.error&&!input.sourceJournalOverflow&&
        !input.canvasArchiveActive&&!input.canvasArchiveArmed&&!input.canvasArchiveOpenStroke&&
        !bridge.enabled&&!bridge.bound&&!bridge.pendingStop&&!bridge.savePending&&!bridge.saveFailed&&
        !bridge.earlyEscapeWaiting&&
        !execution.admissionEnabled&&!execution.pendingStop&&!execution.bound&&
        !execution.consumeDepth&&!execution.callbackDepth&&!execution.nativeUpDepth&&
        !native.enabled&&!native.observersInFlight&&!native.inputsInFlight;
}
}
