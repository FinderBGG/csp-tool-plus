#pragma once
/*
 * TimeLapseExport.h — Clean-Room TimeLapse Export Dialog Enhancement Module
 *
 * Augments the host native timelapse export dialog with custom duration/size
 * fields, extended presets, live pixel dimension readout, and exception-safe
 * child-view attachment rollback. Built strictly on CspPlusCoreApi.h + Win32.
 */

#include <cstdint>

namespace CspPlusTimeLapse {

void Init();
bool Available() noexcept;
void Enable() noexcept;
void Disable() noexcept;
bool IsEnabled() noexcept;

// Registers this module with CspPlusModules under FeatureBits::TimeLapse.
void RegisterWithCore() noexcept;

// Exposed deterministic helper for verifying exception-safe attachment rollback:
// marks attachedMask bit BEFORE invoking addChildFn so a throwing OnChildAdded
// still detaches the partially linked node during rollback.
struct AttachRollbackOps {
    void (*addChild)(void* user, unsigned bitIndex);
    void (*removeChild)(void* user, unsigned bitIndex) noexcept;
};
bool RunAttachWithRollbackTest(unsigned itemCount, const AttachRollbackOps& ops,
                               void* user, unsigned& outDetachedMask) noexcept;

} // namespace CspPlusTimeLapse
