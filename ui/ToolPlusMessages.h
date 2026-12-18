#pragma once
/*
 * ToolPlusMessages.h — In-process native message box facade for Channel B UI
 *
 * Direct in-process call to CspPlus::CspPlusHost::ShowNativeMessage.
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "CspPlusCoreApi.h"

namespace ToolPlusMessages {

inline int Show(HWND owner, const wchar_t* text, const wchar_t* title, UINT flags = MB_OK) noexcept {
    return CspPlus::CspPlusHost::ShowNativeMessage(owner, text, title, flags);
}

} // namespace ToolPlusMessages
