#pragma once

// Audited CSP 5.1 / UDM 4.0.5 adjustment-layer preview scheduling.
namespace ExtraColorPreview {
void Init();
bool Available();
void Enable();
void Disable();
bool IsEnabled();
}
