#pragma once
namespace BrushPerformance {
void Init();
bool Available();
bool IsEnabled();
void Enable();
void Disable();
// Called outside the pixel loop (settings query/normal exit). Counters are
// observational, bounded, and never retain a host/context/pixel pointer.
void Report();
}
