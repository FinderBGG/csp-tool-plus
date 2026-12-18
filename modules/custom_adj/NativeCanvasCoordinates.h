#pragma once

namespace CustomAdjCanvasCoords
{
using Observer = void (*)(const void* view, const double* position);

// Call inside the startup hook transaction so .text is never mutated mid-session.
bool Init();
bool SetObserver(Observer observer);
void SetFilterObserver(Observer observer);
void Convert(double* output, void* retainedView, double* position);
} // namespace CustomAdjCanvasCoords
