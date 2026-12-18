#pragma once
// Temporary, explicitly armed, pass-through diagnostic. No input is replayed.
namespace BrushRouteDiagnostics {
bool Available() noexcept;
void Init();
void Start();
}
