#pragma once
#include <array>
#include <cstdint>
#include <cstdio>
#include "CspModBrushBridge.h"

namespace BrushLabRegionTail {
struct Status {
    bool installed=false,enabled=false,owned=false;
    uint64_t calls=0,forwarded=0,candidateCalls=0,activeCalls=0;
    uint64_t tailAttempts=0,tailAdmitted=0,tailRefused=0;
    uint64_t tailPixels=0,admittedRowPixels=0,nativeTailSamples=0,nativeExceptions=0;
    uint64_t smallCpuAttempts=0,smallCpuSucceeded=0,smallCpuPixels=0,smallCpuDeclined=0,smallCpuErrors=0;
    std::array<uint64_t,15> flushReasons{};
};
// Runtime must first verify/pin the core module (Bridge V1 or legacy R67).
// Installation does not enable this experiment.
bool VerifyBridgeLayout(const CspModBrushBridgeV1& bridge) noexcept;
bool InstallWithBridge(uintptr_t verifiedMain,const CspModBrushBridgeV1& bridge) noexcept;
bool Install(uintptr_t verifiedMain) noexcept;
bool Owned() noexcept;
bool SetEnabled(bool enabled) noexcept;
Status GetStatus() noexcept;
// Appends status JSON fields with trailing commas, matching Runtime writers.
void Write(FILE*) noexcept;
}
