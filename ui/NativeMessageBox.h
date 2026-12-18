#pragma once
#include <cstdint>

namespace NativeMessageBox {

enum class Kind : unsigned { Information = 2, Question = 3, Warning = 4, Error = 5 };
enum class Result : unsigned { Unavailable = 0, Accepted = 1, Cancelled = 2 };

// Uses the selected host's PW message window. No cross-thread modal call;
// failure is never affirmative confirmation.
void Init();
bool Available();
bool OnUiThread();
Result Show(const wchar_t* title, const wchar_t* text, Kind kind = Kind::Information);
Result Confirm(const wchar_t* title, const wchar_t* text, Kind kind = Kind::Warning);
Result ShowUtf8(const char* title, const char* text, Kind kind = Kind::Information);
Result ShowUtf8Owned(uintptr_t callerWindow, const char* title, const char* text, Kind kind = Kind::Information);

} // namespace NativeMessageBox
