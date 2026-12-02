#pragma once
#include "characters.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace lite::combat {
inline constexpr UINT kCharacterCaptureChanged = WM_APP + 73;
HWND showCharactersWindow(HWND owner, CharacterLibrary& library, HWND gameHint = nullptr);
HWND charactersWindow();
bool charactersCapturing();
void refreshCharactersWindow();
} // namespace lite::combat
