#pragma once
namespace BrushLabLifecycle {
// Registration evidence only. Never establishes runtime hook verification.
void Record(const char* event, bool success, long sdkResult) noexcept;
}
