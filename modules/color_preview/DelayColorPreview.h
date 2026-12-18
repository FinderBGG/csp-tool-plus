#pragma once
// Verified CSP 5.1 / UDM 4.0.5 threshold and gradient layer timer coalescing.
namespace DelayColorPreview {
void Init();
bool Available();
void Enable();
void Disable();
bool IsEnabled();
}
